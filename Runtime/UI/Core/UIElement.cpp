#include "UI/Core/UIElement.h"

#include <cstring>
#include "UI/Core/UIScheduler.h"

#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Rendering/UIRenderKey.h"
#include "UI/Core/DisabledScope.h"
#include "UI/Core/IdentityScope.h"
#include "UI/Core/PanelStylePool.h"
#include "UI/Layout/LayoutNode.h"
#include "UI/Layout/YogaLayoutEngine.h"
#include "Jobs/JobSystem.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace NLS::UI
{
    namespace
    {
        // The shared background fill: a quad normally, a rounded fan when the style asks for corners. The fan keeps
        // hit testing and layout rectangular, which is what every caller already assumes.
        NLS::UI::UITransform2D MakeElementTransform(const NLS::UI::UIStyle& style,
            const NLS::Maths::Rect& rect)
        {
            const bool hasTransform =
                style.translate.x != 0.0f || style.translate.y != 0.0f ||
                style.scale.x != 1.0f || style.scale.y != 1.0f || style.rotate != 0.0f;
            if (!hasTransform)
                return {};
            const float originX = rect.x + style.transformOrigin.x * rect.width;
            const float originY = rect.y + style.transformOrigin.y * rect.height;
            const float radians = style.rotate * 3.14159265358979323846f / 180.0f;
            NLS::UI::UITransform2D transform;
            transform.scale = style.scale;
            transform.rotation = radians;
            const NLS::Maths::Vector2 mappedOrigin = transform.Apply({ originX, originY });
            transform.translation = {
                originX + style.translate.x - mappedOrigin.x,
                originY + style.translate.y - mappedOrigin.y };
            return transform;
        }

        void AddStyleBackground(NLS::UI::UIDrawSnapshot& snapshot, const NLS::Maths::Rect& rect,
            const NLS::Maths::Vector4& radii, const std::array<float, 4>& color, const uint32_t clipIndex,
            const uint64_t depth)
        {
            if (rect.width <= 0.0f || rect.height <= 0.0f)
                return;
            const float maxRadius = (std::min)(rect.width, rect.height) * 0.5f;
            const float topLeft = (std::min)(radii.x, maxRadius);
            const float topRight = (std::min)(radii.y, maxRadius);
            const float bottomRight = (std::min)(radii.z, maxRadius);
            const float bottomLeft = (std::min)(radii.w, maxRadius);
            if (topLeft <= 0.0f && topRight <= 0.0f && bottomRight <= 0.0f && bottomLeft <= 0.0f)
            {
                snapshot.AddQuad(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height, color, clipIndex, 0u, depth);
                return;
            }

            constexpr int segments = 6;
            std::vector<std::array<float, 2>> points;
            points.reserve(static_cast<size_t>(segments + 1) * 4u);
            const float pi = 3.14159265358979323846f;
            const auto arc = [&](const float cx, const float cy, const float radius,
                const float start, const float end)
            {
                if (radius <= 0.0f)
                {
                    points.push_back({ cx, cy });
                    return;
                }
                for (int step = 0; step <= segments; ++step)
                {
                    const float angle = start + (end - start) * static_cast<float>(step) / static_cast<float>(segments);
                    points.push_back({ cx + radius * std::cos(angle), cy + radius * std::sin(angle) });
                }
            };
            arc(rect.x + topLeft, rect.y + topLeft, topLeft, pi, pi * 1.5f);
            arc(rect.x + rect.width - topRight, rect.y + topRight, topRight, pi * 1.5f, pi * 2.0f);
            arc(rect.x + rect.width - bottomRight, rect.y + rect.height - bottomRight,
                bottomRight, 0.0f, pi * 0.5f);
            arc(rect.x + bottomLeft, rect.y + rect.height - bottomLeft, bottomLeft, pi * 0.5f, pi);
            snapshot.AddTriangleFan(points, color, clipIndex, depth);
        }

        void AddRoundedBorder(NLS::UI::UIDrawSnapshot& snapshot, const NLS::Maths::Rect& rect,
            const NLS::Maths::Vector4& requestedRadii, const float width,
            const std::array<float, 4>& color, const uint32_t clipIndex, const uint64_t depth)
        {
            if (width <= 0.0f || rect.width <= 0.0f || rect.height <= 0.0f)
                return;

            const float maxRadius = (std::min)(rect.width, rect.height) * 0.5f;
            const float topLeft = (std::clamp)(requestedRadii.x, 0.0f, maxRadius);
            const float topRight = (std::clamp)(requestedRadii.y, 0.0f, maxRadius);
            const float bottomRight = (std::clamp)(requestedRadii.z, 0.0f, maxRadius);
            const float bottomLeft = (std::clamp)(requestedRadii.w, 0.0f, maxRadius);
            if (topLeft <= 0.0f && topRight <= 0.0f && bottomRight <= 0.0f && bottomLeft <= 0.0f)
            {
                snapshot.AddQuad(rect.x, rect.y, rect.x + rect.width, rect.y + width, color, clipIndex, 0u, depth);
                snapshot.AddQuad(rect.x, rect.y + rect.height - width,
                    rect.x + rect.width, rect.y + rect.height, color, clipIndex, 0u, depth);
                snapshot.AddQuad(rect.x, rect.y, rect.x + width, rect.y + rect.height, color, clipIndex, 0u, depth);
                snapshot.AddQuad(rect.x + rect.width - width, rect.y,
                    rect.x + rect.width, rect.y + rect.height, color, clipIndex, 0u, depth);
                return;
            }

            const float right = rect.x + rect.width;
            const float bottom = rect.y + rect.height;
            if (right - topRight > rect.x + topLeft)
                snapshot.AddQuad(rect.x + topLeft, rect.y, right - topRight, rect.y + width,
                    color, clipIndex, 0u, depth);
            if (right - bottomRight > rect.x + bottomLeft)
                snapshot.AddQuad(rect.x + bottomLeft, bottom - width, right - bottomRight, bottom,
                    color, clipIndex, 0u, depth);
            if (bottom - bottomLeft > rect.y + topLeft)
                snapshot.AddQuad(rect.x, rect.y + topLeft, rect.x + width, bottom - bottomLeft,
                    color, clipIndex, 0u, depth);
            if (bottom - bottomRight > rect.y + topRight)
                snapshot.AddQuad(right - width, rect.y + topRight, right, bottom - bottomRight,
                    color, clipIndex, 0u, depth);

            constexpr float pi = 3.14159265358979323846f;
            constexpr uint32_t cornerSegments = 6u;
            const auto drawCorner = [&](const float centerX, const float centerY,
                const float radius, const float startAngle)
            {
                if (radius <= 0.0f)
                    return;
                snapshot.AddRing({ centerX, centerY }, (std::max)(0.0f, radius - width), radius,
                    startAngle, pi * 0.5f, color, cornerSegments, clipIndex, depth);
            };
            drawCorner(rect.x + topLeft, rect.y + topLeft, topLeft, pi);
            drawCorner(right - topRight, rect.y + topRight, topRight, pi * 1.5f);
            drawCorner(right - bottomRight, bottom - bottomRight, bottomRight, 0.0f);
            drawCorner(rect.x + bottomLeft, bottom - bottomLeft, bottomLeft, pi * 0.5f);
        }

        // One split per frame is the useful shape: the first wide subtree schedules its children and every job runs
        // the ordinary serial walk below it. A second level would mean a worker scheduling and waiting on more work,
        // which buys little on trees that are already wide enough to fill the workers.
        uint32_t PaintSplitBudget(const UIPaintSchedule schedule)
        {
            if (schedule == UIPaintSchedule::Serial)
                return 0u;
            if (!NLS::Base::IsJobSystemInitialized() || NLS::Base::GetJobWorkerCount() == 0u)
                return 0u;
            // Paint may run from a job of another system (a headless render capture, say). Scheduling and waiting
            // from inside a worker is what this deliberate single-split design avoids entirely.
            if (NLS::Base::IsExecutingJobWorkerThread())
                return 0u;
            return 1u;
        }

        // Below this many nodes a job costs more than the subtree can pay back. The counter stops at the limit.
        constexpr uint32_t kMinParallelPaintNodes = 32u;

        // A subtree is worth scheduling only when it holds enough elements to pay for the job bookkeeping. The walk
        // stops counting at the limit: what the decision needs is whether the subtree reaches it, not its exact size.
        uint32_t CountPaintNodes(const NLS::UI::UIElement& element, const uint32_t limit)
        {
            uint32_t count = 1u;
            if (limit <= 1u || (element.IsSubtreePaintCacheEnabled() && !element.IsPaintDirty() && !element.IsStyleDirty() && !element.IsLayoutDirty()))
                return count;
            for (const auto& child : element.GetChildren())
            {
                if (!child)
                    continue;
                count += CountPaintNodes(*child, limit - count);
                if (count >= limit)
                    break;
            }
            return count;
        }

        // Appends one subtree snapshot to the snapshot the parent is building. The local indices -- vertices, indices,
        // clips and text-run batch anchors -- are local to the child walk, so they all move by the parent's current
        // sizes. Batch order is preserved by appending in paint order, which is what keeps the merged frame identical
        // to the serial one.
        void MergeDrawSnapshots(NLS::UI::UIDrawSnapshot& target, NLS::UI::UIDrawSnapshot&& source)
        {
            const uint32_t vertexBase = static_cast<uint32_t>(target.vertices.size());
            const uint32_t indexBase = static_cast<uint32_t>(target.indices.size());
            const uint32_t batchBase = static_cast<uint32_t>(target.batches.size());

            // Clips are remapped by value rather than by offset: a child that inherits its parent's clip produces a
            // local entry for the same rectangle, and appending it again would grow the clip texture every frame.
            std::vector<uint32_t> clipRemap(source.clips.size(), NLS::UI::UIClipIndexNone);
            for (size_t clipIndex = 0u; clipIndex < source.clips.size(); ++clipIndex)
            {
                const auto& clip = source.clips[clipIndex];
                uint32_t mapped = NLS::UI::UIClipIndexNone;
                for (size_t existing = 0u; existing < target.clips.size(); ++existing)
                {
                    const auto& candidate = target.clips[existing];
                    if (candidate.left == clip.left && candidate.top == clip.top &&
                        candidate.right == clip.right && candidate.bottom == clip.bottom)
                    {
                        mapped = static_cast<uint32_t>(existing);
                        break;
                    }
                }
                if (mapped == NLS::UI::UIClipIndexNone)
                {
                    mapped = static_cast<uint32_t>(target.clips.size());
                    target.clips.push_back(clip);
                }
                clipRemap[clipIndex] = mapped;
            }

            const auto maskBases = NLS::UI::AppendMaskData(target, source);
            for (auto& batch : source.batches)
            {
                batch.firstVertex += vertexBase;
                batch.firstIndex += indexBase;
                if (batch.clipIndex != NLS::UI::UIClipIndexNone && batch.clipIndex < clipRemap.size())
                    batch.clipIndex = clipRemap[batch.clipIndex];
                batch.maskStackIndex = NLS::UI::RemapMaskStackIndex(batch.maskStackIndex, maskBases.stackBase);
            }
            for (auto& run : source.textRuns)
            {
                run.batchAnchor += batchBase;
                if (run.clipIndex != NLS::UI::UIClipIndexNone && run.clipIndex < clipRemap.size())
                    run.clipIndex = clipRemap[run.clipIndex];
                run.maskStackIndex = NLS::UI::RemapMaskStackIndex(run.maskStackIndex, maskBases.stackBase);
            }

            target.vertices.insert(target.vertices.end(),
                std::make_move_iterator(source.vertices.begin()), std::make_move_iterator(source.vertices.end()));
            target.indices.insert(target.indices.end(),
                std::make_move_iterator(source.indices.begin()), std::make_move_iterator(source.indices.end()));
            target.batches.insert(target.batches.end(),
                std::make_move_iterator(source.batches.begin()), std::make_move_iterator(source.batches.end()));
            target.textRuns.insert(target.textRuns.end(),
                std::make_move_iterator(source.textRuns.begin()), std::make_move_iterator(source.textRuns.end()));

            target.diagnostics.nodeCount += source.diagnostics.nodeCount;
            target.diagnostics.visibleNodeCount += source.diagnostics.visibleNodeCount;
            target.diagnostics.batchCount = static_cast<uint32_t>(target.batches.size());
            target.diagnostics.clipCount = static_cast<uint32_t>(target.clips.size());
            target.diagnostics.textRunCount = static_cast<uint32_t>(target.textRuns.size());
            target.diagnostics.maskLayerCount = static_cast<uint32_t>(target.maskLayers.size());
            target.diagnostics.maskStackCount = static_cast<uint32_t>(target.maskStacks.size());
            target.diagnostics.paintBlockHitCount += source.diagnostics.paintBlockHitCount;
            target.diagnostics.paintBlockRebuildCount += source.diagnostics.paintBlockRebuildCount;
            target.diagnostics.subtreeBlockHitCount += source.diagnostics.subtreeBlockHitCount;
            target.diagnostics.subtreeBlockRebuildCount += source.diagnostics.subtreeBlockRebuildCount;
            target.diagnostics.subtreeBlockSkippedNodeCount += source.diagnostics.subtreeBlockSkippedNodeCount;
            target.diagnostics.uploadedVertexBytes =
                static_cast<uint64_t>(target.vertices.size()) * sizeof(NLS::UI::UIDrawVertex);
            target.diagnostics.uploadedIndexBytes =
                static_cast<uint64_t>(target.indices.size()) * sizeof(uint32_t);
        }
    }

    struct UIParallelPaintJob final : NLS::Base::IJobParallelFor
    {
        const NLS::UI::UIElement* const* children = nullptr;
        NLS::UI::UiPaintContext baseContext {};
        NLS::UI::UIDrawSnapshot* outputs = nullptr;

        void Execute(const uint32_t index)
        {
            outputs[index].frameId = baseContext.Snapshot().frameId;
            NLS::UI::UiPaintContext context = baseContext.WithSurface(outputs[index]);
            // The parent already consumed the split budget: a paint job must not schedule its own child jobs and
            // wait for them from a worker thread. Below this split the walk is the ordinary serial one.
            context.SetParallelSplitBudget(0u);
            children[index]->BuildDrawSnapshotInternal(context);
        }
    };

    UIElement::~UIElement()
    {
        PanelStylePool::Recycle(m_style);
        PanelStylePool::Recycle(m_authoredStyle);
    }

    UIStyle& UIElement::EnsureAuthoredStyle()
    {
        if (!m_authoredStyle)
            m_authoredStyle = PanelStylePool::Acquire(nullptr);
        return *m_authoredStyle;
    }

    template<typename Function>
    void UIElement::ApplyAuthoredStyleChange(Function&& change)
    {
        UIStyle& authored = EnsureAuthoredStyle();
        change(authored);
        if (m_style)
            change(*m_style);
        else
            m_style = PanelStylePool::Acquire(&authored);
        MarkPaintDirty();
        MarkStyleDirty();
    }

    void UIElement::EnsureLayoutNode()
    {
        // Created on first use so only elements with layout work allocate a Yoga node; documents can hold thousands.
        if (!m_layoutNode)
            m_layoutNode = std::make_unique<LayoutNode>();
    }

    void UIElement::LayoutWith(const NLS::Maths::Vector2 surface, const float scale)
    {
        YogaLayoutEngine engine;
        engine.GetDirtyTracker().MarkAll();
        engine.Attach(*this);
        engine.Calculate(surface.x, surface.y, scale);
        ApplyComputedLayout();
    }

    void UIElement::ApplyComputedLayout()
    {
        // The engine already arrived at these rectangles; this only copies them onto the elements that hit
        // testing, painting and the scroll region read. A hidden element still walks its subtree, because a
        // hidden element's children keep the geometry they had -- hiding does not reflow anything.
        if (m_layoutNode)
        {
            const NLS::Maths::Rect previousRect = m_layoutRect;
            const float left = m_layoutNode->GetLeft();
            const float top = m_layoutNode->GetTop();
            const float width = m_layoutNode->GetWidth();
            const float height = m_layoutNode->GetHeight();

            // Keep the viewport at Yoga's resolved position. The scroll offset is applied only to descendants
            // during paint and hit testing; moving this rect would move the viewport and its clip along with them.
            m_layoutRect = { left, top, width, height };

            if (previousRect.x != m_layoutRect.x || previousRect.y != m_layoutRect.y ||
                previousRect.width != m_layoutRect.width || previousRect.height != m_layoutRect.height)
            {
                GeometryChangedEvent event;
                event.oldRect = previousRect;
                event.newRect = m_layoutRect;
                event.SetTarget(this);
                InvokeEventCallbacks(event, false);
            }
        }

        for (const auto& child : m_children)
        {
            if (child)
                child->ApplyComputedLayout();
        }
    }

    namespace
    {
        float ClampDimension(float value, float minimum, float maximum)
        {
            value = std::max(0.0f, value);
            if (minimum > 0.0f)
                value = std::max(value, minimum);
            if (maximum > 0.0f)
                value = std::min(value, maximum);
            return value;
        }

        // Marks the inheritable text properties a caller put into a style. UIStyle has presence flags for these, but
        // a builder or document parser should not have to remember to set each one; the authored base infers presence
        // by comparing the value with the default. The one case this cannot distinguish is a caller explicitly
        // authoring the default (for example text-align: left on a child of a centred parent), which is the same
        // limitation a CSS declaration equal to the initial value has.
        void InferAuthoredStyleFlags(UIStyle& style)
        {
            // A style handed to SetStyle is authored, even when the caller copied a previously resolved style into
            // it. Clearing the inherited markers keeps the next sheet pass from treating it as an ancestor value.
            style.colorInherited = false;
            style.fontInherited = false;
            const UIStyle defaults{};
            style.colorSpecified = style.colorSpecified || style.color != defaults.color;
            style.fontSizeSpecified = style.fontSizeSpecified || style.fontSize != defaults.fontSize;
            style.fontSpecified = style.fontSpecified || style.fontAssetId != defaults.fontAssetId ||
                !style.fontAssetPath.empty();
            style.fontStyleSpecified = style.fontStyleSpecified || style.fontStyle != defaults.fontStyle;
            style.textAlignSpecified = style.textAlignSpecified || style.textAlign != defaults.textAlign;
            style.whiteSpaceSpecified = style.whiteSpaceSpecified || style.whiteSpace != defaults.whiteSpace;
            style.textOverflowSpecified = style.textOverflowSpecified || style.textOverflow != defaults.textOverflow;
            style.textOverflowPositionSpecified = style.textOverflowPositionSpecified ||
                style.textOverflowPosition != defaults.textOverflowPosition;
            style.lineHeightSpecified = style.lineHeightSpecified || style.lineHeight != defaults.lineHeight;
            style.letterSpacingSpecified = style.letterSpacingSpecified ||
                style.letterSpacing != defaults.letterSpacing;
            style.wordSpacingSpecified = style.wordSpacingSpecified || style.wordSpacing != defaults.wordSpacing;
            style.paragraphSpacingSpecified = style.paragraphSpacingSpecified ||
                style.paragraphSpacing != defaults.paragraphSpacing;
            style.textIndentSpecified = style.textIndentSpecified || style.textIndent != defaults.textIndent;
            style.textTransformSpecified = style.textTransformSpecified ||
                style.textTransform != defaults.textTransform;
        }

        // How wide each column of a grid is.
        //
        // One function for both the measure and the arrange pass, because the two have to agree about a column's width
        // down to the float: a grid that measured columns by one rule and placed them by another would put a cell in the
        // wrong column at the boundary between the two.
        //
        // A grid with no column specification divides its content equally, which is what every grid built before the
        // field existed asked for and what a simple table of numbers wants.
        std::vector<float> ResolveGridColumns(const UILayoutParams& layout, const float availableWidth)
        {
            const auto columns = std::max(1u, layout.gridColumns);
            std::vector<float> widths(columns, 0.0f);

            if (layout.gridColumnWidths.size() != columns)
            {
                // Either no specification, or one that contradicts the column count. Same widths is the only answer
                // that does not invent an intention.
                const float each = availableWidth / static_cast<float>(columns);
                for (auto& width : widths)
                    width = each;
                return widths;
            }

            // Fixed columns take their extent; what is left is shared by the proportional and stretching ones.
            float fixedTotal = 0.0f;
            float shareableWeight = 0.0f;
            for (const auto& column : layout.gridColumnWidths)
            {
                if (column.kind == UIGridColumnKind::Fixed)
                    fixedTotal += std::max(0.0f, column.extent);
                else if (column.kind == UIGridColumnKind::Proportional || column.kind == UIGridColumnKind::Stretch)
                    shareableWeight += std::max(0.0f, column.weight);
            }

            const float remaining = std::max(0.0f, availableWidth - fixedTotal - layout.spacing
                * static_cast<float>(columns - 1u));
            for (size_t index = 0u; index < columns; ++index)
            {
                const auto& column = layout.gridColumnWidths[index];
                if (column.kind == UIGridColumnKind::Fixed)
                {
                    widths[index] = std::max(0.0f, column.extent);
                }
                else if (column.kind == UIGridColumnKind::Same)
                {
                    // A Same column beside specified ones takes an equal share of what is left, which is what a caller
                    // writing Fixed + Same expects: the same column grows instead of being pinned to whatever the
                    // unspecified others left behind.
                    widths[index] = shareableWeight > 0.0f ? 0.0f
                        : remaining / static_cast<float>(std::max(1u, columns));
                }
                else
                {
                    widths[index] = shareableWeight > 0.0f
                        ? remaining * (std::max(0.0f, column.weight) / shareableWeight)
                        : 0.0f;
                }
            }
            return widths;
        }

        NLS::UI::UIClipRect IntersectClip(
            const NLS::UI::UIClipRect& lhs,
            const NLS::UI::UIClipRect& rhs)
        {
            return {
                std::max(lhs.left, rhs.left),
                std::max(lhs.top, rhs.top),
                std::min(lhs.right, rhs.right),
                std::min(lhs.bottom, rhs.bottom) };
        }

        NLS::UI::UIClipRect RectToClip(const NLS::Maths::Rect& rect)
        {
            return { rect.x, rect.y, rect.x + rect.width, rect.y + rect.height };
        }

    }

    UIElement::UIElement(
        const UIElementType type,
        std::string name,
        NLS::Guid nodeGuid)
        : m_name(std::move(name)),
          m_type(type),
          m_nodeGuid(nodeGuid.IsValid() ? nodeGuid : NLS::Guid::New())
    {
        // The element's identity starts from its name, combined with whatever scope is open.
        //
        // The name is what a caller uses to tell its elements apart, and an open scope is what tells
        // two calls of the same builder apart. Taking both here rather than at SetIdentity is what
        // makes a reused builder produce distinct identities without the builder knowing it is being
        // reused -- which is the whole reason the scope exists.
        if (IdentityScope::Depth() > 0u && IsIdentityScopeAutomatic())
            m_identity = IdentityScope::CombineName(m_name);
        // An element built inside a disabled scope comes out disabled, so a builder that knows
        // nothing about scopes still honours one. The hit test refuses the element and never
        // descends, which is what makes the whole subtree unavailable from this one flag.
        if (DisabledScope::IsActive())
            ApplyAuthoredStyleChange([](UIStyle& style) { style.enabled = false; });
    }

    uint64_t UIElement::GetRenderKey() const
    {
        // A caller-assigned identity is the most precise stable key a builder can give. Documents otherwise identify
        // nodes by their GUID. An element with neither is rebuilt every pass rather than keyed by its address, which
        // would change as soon as the tree is reconstructed.
        if (m_identity != 0u)
            return m_identity;
        if (m_nodeGuid != NLS::Guid::Empty())
            return std::hash<NLS::Guid>{}(m_nodeGuid);
        return 0u;
    }

    void UIElement::SetName(std::string name)
    {
        if (m_name == name)
            return;
        m_name = std::move(name);
        MarkPaintDirty();
        MarkStyleDirty();
    }

    void UIElement::SetClassName(std::string className)
    {
        if (m_className == className)
            return;
        m_className = std::move(className);
        m_classes.clear();
        if (!m_className.empty())
            m_classes.push_back(m_className);
        MarkPaintDirty();
        MarkStyleDirty();
    }

    void UIElement::AddClass(std::string className)
    {
        if (className.empty() || HasClass(className))
            return;
        m_classes.push_back(std::move(className));
        if (m_className.empty())
            m_className = m_classes.front();
        MarkPaintDirty();
        MarkStyleDirty();
    }

    bool UIElement::RemoveClass(const std::string_view className)
    {
        const auto found = std::find_if(m_classes.begin(), m_classes.end(),
            [className](const std::string& candidate) { return candidate == className; });
        if (found == m_classes.end())
            return false;
        m_classes.erase(found);
        if (m_className == className)
            m_className = m_classes.empty() ? std::string{} : m_classes.front();
        MarkPaintDirty();
        MarkStyleDirty();
        return true;
    }

    bool UIElement::HasClass(const std::string_view className) const
    {
        for (size_t i = 0; i < m_classes.size(); ++i)
            if (m_classes[i] == className)
                return true;
        return false;
    }

    void UIElement::ClearClasses()
    {
        m_classes.clear();
        m_className.clear();
        MarkPaintDirty();
        MarkStyleDirty();
    }

    void UIElement::SetPickingMode(const UIPickingMode mode)
    {
        m_pickingMode = mode;
    }

    void UIElement::SetFocusable(const bool focusable)
    {
        m_focusable = focusable;
        m_focusableSpecified = true;
    }

    void UIElement::SetDelegatesFocus(const bool delegates)
    {
        m_delegatesFocus = delegates;
    }

    void UIElement::SetTooltip(std::string tooltip)
    {
        m_tooltip = std::move(tooltip);
    }

    void UIElement::SetUsageHints(const UIUsageHints hints)
    {
        m_usageHints = hints;
    }

    UIScheduler& UIElement::GetScheduler()
    {
        if (!m_scheduler)
            m_scheduler = std::make_unique<UIScheduler>();
        return *m_scheduler;
    }

    void UIElement::SetTransform(const UITransform2D& transform)
    {
        m_transform = transform;
        MarkPaintDirty();
    }

    void UIElement::PropagateRenderData(const UITransform2D& parentTransform, const NLS::Maths::Rect& parentClip)
    {
        m_renderData.worldTransform = UITransform2D::Combine(parentTransform, m_transform);
        m_renderData.opacity = CurrentStyle().opacity;
        m_renderData.visible = IsVisible();
        m_renderData.worldClip = parentClip;

        const bool clips = m_layout.clipChildren || m_layout.mode == UILayoutMode::Scroll;
        if (clips && m_layoutRect.width > 0.0f && m_layoutRect.height > 0.0f)
        {
            const NLS::Maths::Rect localClip{ m_layoutRect.x + m_renderData.worldTransform.translation.x,
                m_layoutRect.y + m_renderData.worldTransform.translation.y,
                m_layoutRect.width, m_layoutRect.height };
            if (parentClip.width <= 0.0f || parentClip.height <= 0.0f)
            {
                m_renderData.worldClip = localClip;
            }
            else
            {
                const float left = (std::max)(parentClip.x, localClip.x);
                const float top = (std::max)(parentClip.y, localClip.y);
                const float right = (std::min)(parentClip.x + parentClip.width, localClip.x + localClip.width);
                const float bottom = (std::min)(parentClip.y + parentClip.height, localClip.y + localClip.height);
                m_renderData.worldClip = { left, top, (std::max)(0.0f, right - left), (std::max)(0.0f, bottom - top) };
            }
        }

        for (const auto& child : m_children)
        {
            if (child)
                child->PropagateRenderData(m_renderData.worldTransform, m_renderData.worldClip);
        }
    }

    void UIElement::SetAccessibilityRole(const UIAccessibilityRole role)
    {
        m_accessibilityRole = role;
    }

    void UIElement::SetAccessibilityLabel(std::string label)
    {
        m_accessibilityLabel = std::move(label);
    }

    void UIElement::SetAccessibilityHint(std::string hint)
    {
        m_accessibilityHint = std::move(hint);
    }

    bool UIElement::ContainsElement(const UIElement* candidate) const
    {
        if (!candidate) return false;
        if (this == candidate) return true;
        return std::any_of(m_children.begin(), m_children.end(), [candidate](const auto& child) {
            return child && child->ContainsElement(candidate);
        });
    }

    UIElement& UIElement::AddChild(std::unique_ptr<UIElement> child)
    {
        return InsertChild(m_children.size(), std::move(child));
    }

    UIElement& UIElement::InsertChild(const size_t index, std::unique_ptr<UIElement> child)
    {
        if (index > m_children.size())
            throw std::out_of_range("UIElement child index exceeds the child count");
        if (!child)
            throw std::invalid_argument("UIElement::InsertChild requires a non-null child");
        for (auto* ancestor = this; ancestor != nullptr; ancestor = ancestor->m_parent)
        {
            if (ancestor == child.get())
                throw std::invalid_argument("UIElement::InsertChild would create a cycle");
        }

        auto& inserted = *child;
        m_children.insert(m_children.begin() + static_cast<std::ptrdiff_t>(index), std::move(child));
        inserted.m_parent = this;
        inserted.m_styleDirty = true;
        inserted.m_localStyleDirty = true;
        MarkLayoutDirty();
        MarkStylePathDirty();
        if (inserted.SubtreeCanPaintFromTime())
            DisableSubtreeCacheOnAncestors();
        return inserted;
    }

    std::unique_ptr<UIElement> UIElement::RemoveChild(UIElement& child)
    {
        const auto iterator = std::find_if(
            m_children.begin(),
            m_children.end(),
            [&child](const auto& candidate) { return candidate.get() == &child; });
        if (iterator == m_children.end())
            return nullptr;

        auto result = std::move(*iterator);
        m_children.erase(iterator);
        result->m_parent = nullptr;
        ++result->m_generation;
        MarkLayoutDirty();
        MarkStylePathDirty();
        return result;
    }

    void UIElement::ClearChildren()
    {
        for (auto& child : m_children)
        {
            if (child)
            {
                child->m_parent = nullptr;
                ++child->m_generation;
            }
        }
        m_children.clear();
        MarkLayoutDirty();
        MarkStyleDirty();
    }

    std::vector<std::unique_ptr<UIElement>> UIElement::TakeChildren()
    {
        // The children leave detached: their parent pointer is cleared and their generation bumped, exactly as
        // ClearChildren does, because a caller that takes them is about to put them somewhere else and an
        // element that still believes it has a parent would be found from two places.
        for (auto& child : m_children)
        {
            if (child)
            {
                child->m_parent = nullptr;
                ++child->m_generation;
            }
        }

        std::vector<std::unique_ptr<UIElement>> taken = std::move(m_children);
        m_children.clear();
        MarkLayoutDirty();
        MarkStyleDirty();
        return taken;
    }

    void UIElement::SetChildren(std::vector<std::unique_ptr<UIElement>> children)
    {
        for (auto& child : m_children)
        {
            if (child)
            {
                child->m_parent = nullptr;
                ++child->m_generation;
            }
        }

        m_children = std::move(children);

        for (auto& child : m_children)
        {
            if (child)
            {
                child->m_parent = this;
                ++child->m_generation;
            }
        }

        MarkLayoutDirty();
        MarkStyleDirty();
        for (const auto& child : m_children)
        {
            if (child && child->SubtreeCanPaintFromTime())
            {
                DisableSubtreeCacheOnAncestors();
                break;
            }
        }
    }

    UIElement* UIElement::FindByGuid(const NLS::Guid& guid)
    {
        if (m_nodeGuid == guid)
            return this;
        for (auto& child : m_children)
        {
            if (auto* result = child->FindByGuid(guid))
                return result;
        }
        return nullptr;
    }

    const UIElement* UIElement::FindByGuid(const NLS::Guid& guid) const
    {
        if (m_nodeGuid == guid)
            return this;
        for (const auto& child : m_children)
        {
            if (const auto* result = child->FindByGuid(guid))
                return result;
        }
        return nullptr;
    }

    UIElement* UIElement::FindByName(const std::string& name)
    {
        if (m_name == name)
            return this;
        for (auto& child : m_children)
        {
            if (auto* result = child->FindByName(name))
                return result;
        }
        return nullptr;
    }

    const UIElement* UIElement::FindByName(const std::string& name) const
    {
        if (m_name == name)
            return this;
        for (const auto& child : m_children)
        {
            if (const auto* result = child->FindByName(name))
                return result;
        }
        return nullptr;
    }

    void UIElement::SetLayout(const UILayoutParams& layout)
    {
        m_authoredLayout = layout;
        m_layout = layout;
        MarkLayoutDirty();
        MarkStylePathDirty();
    }

    void UIElement::SetResolvedLayout(const UILayoutParams& layout)
    {
        if (m_layout == layout)
            return;
        m_layout = layout;
        MarkLayoutDirty();
    }

    void UIElement::SetStyle(const UIStyle& style)
    {
        UIStyle& authored = EnsureAuthoredStyle();
        authored = style;
        InferAuthoredStyleFlags(authored);
        SetResolvedStyle(authored);
        MarkStyleDirty();
    }

    const UIStyle& UIElement::GetAuthoredStyle() const
    {
        static const UIStyle defaults{};
        return m_authoredStyle != nullptr ? *m_authoredStyle : defaults;
    }

    void UIElement::SetResolvedStyle(const UIStyle& style)
    {
        const bool needsLayout = !m_style || m_style->visible != style.visible || m_style->fontAssetId != style.fontAssetId || m_style->fontSize != style.fontSize || m_style->fontStyle != style.fontStyle || m_style->fontWeight != style.fontWeight || m_style->fontFamily != style.fontFamily || m_style->fontVariant != style.fontVariant || m_style->letterSpacing != style.letterSpacing || m_style->wordSpacing != style.wordSpacing || m_style->whiteSpace != style.whiteSpace || m_style->lineHeight != style.lineHeight || m_style->paragraphSpacing != style.paragraphSpacing || m_style->textIndent != style.textIndent || m_style->textTransform != style.textTransform || m_style->borderWidth != style.borderWidth || m_style->borderLeftWidth != style.borderLeftWidth || m_style->borderRightWidth != style.borderRightWidth || m_style->borderTopWidth != style.borderTopWidth || m_style->borderBottomWidth != style.borderBottomWidth;
        if (m_style)
            *m_style = style;
        else
            m_style = PanelStylePool::Acquire(&style);
        if (needsLayout)
            MarkLayoutDirty();
        MarkPaintDirty();
    }

    void UIElement::ApplyStyleTarget(const UIStyle& target, const double nowSeconds)
    {
        std::span<const UIStyleTransitionSpec> specs = target.transitionSpecs;
        UIStyleTransitionSpec legacy;
        if (specs.empty())
        {
            if (target.transitionProperties == 0u || !(target.transitionDuration > 0.0f))
            {
                m_styleTransitionFrom.reset();
                SetResolvedStyle(target);
                return;
            }
            legacy.properties = target.transitionProperties;
            legacy.duration = target.transitionDuration;
            legacy.delay = target.transitionDelay;
            legacy.easing = target.transitionEasing;
            specs = {&legacy, 1u};
        }

        const auto sameStyle = [](const UIStyle& left, const UIStyle& right)
        {
            return left.opacity == right.opacity && left.backgroundColor == right.backgroundColor &&
                left.color == right.color && left.translate == right.translate &&
                left.scale == right.scale && left.rotate == right.rotate;
        };

        if (m_styleTransitionFrom == nullptr)
        {
            if (sameStyle(CurrentStyle(), target))
            {
                SetResolvedStyle(target);
                return;
            }
            m_styleTransitionFrom = std::make_unique<UIStyle>(CurrentStyle());
            m_styleTransitionStart = nowSeconds;
        }

        const double elapsed = nowSeconds - m_styleTransitionStart;
        double maxEnd = 0.0;
        for (const auto& spec : specs)
            maxEnd = (std::max)(maxEnd, static_cast<double>(spec.delay) + spec.duration);
        if (elapsed >= maxEnd)
        {
            m_styleTransitionFrom.reset();
            SetResolvedStyle(target);
            return;
        }

        UIStyle blended = target;
        const auto lerp = [](float from, float to, float t) { return from + (to - from) * t; };
        const auto lerpColor = [&lerp](const NLS::Maths::Color& from, const NLS::Maths::Color& to, float t)
        {
            return NLS::Maths::Color{ lerp(from.r, to.r, t), lerp(from.g, to.g, t),
                lerp(from.b, to.b, t), lerp(from.a, to.a, t) };
        };
        const auto progress = [&](const uint32_t mask, float& t) -> bool
        {
            for (const auto& spec : specs)
            {
                if ((spec.properties & mask) == 0u)
                    continue;
                const double value = (elapsed - spec.delay) / spec.duration;
                t = static_cast<float>((std::max)(0.0, (std::min)(1.0, value)));
                switch (spec.easing)
                {
                case UIEasing::EaseIn: t = t * t; break;
                case UIEasing::EaseOut: t = 1.0f - (1.0f - t) * (1.0f - t); break;
                case UIEasing::EaseInOut:
                    t = t < 0.5f ? 2.0f * t * t : 1.0f - 2.0f * (1.0f - t) * (1.0f - t);
                    break;
                case UIEasing::Linear:
                default: break;
                }
                return true;
            }
            return false;
        };
        float t = 1.0f;
        if (progress(TransitionBackgroundColor, t))
            blended.backgroundColor = lerpColor(m_styleTransitionFrom->backgroundColor, target.backgroundColor, t);
        if (progress(TransitionColor, t))
            blended.color = lerpColor(m_styleTransitionFrom->color, target.color, t);
        if (progress(TransitionOpacity, t))
            blended.opacity = lerp(m_styleTransitionFrom->opacity, target.opacity, t);
        if (progress(TransitionBorder, t))
        {
            blended.borderWidth = lerp(m_styleTransitionFrom->borderWidth, target.borderWidth, t);
            blended.borderColor = lerpColor(m_styleTransitionFrom->borderColor, target.borderColor, t);
        }
        if (progress(TransitionCornerRadius, t))
            blended.cornerRadius = lerp(m_styleTransitionFrom->cornerRadius, target.cornerRadius, t);
        if (progress(TransitionTranslate, t))
            blended.translate = { lerp(m_styleTransitionFrom->translate.x, target.translate.x, t),
                lerp(m_styleTransitionFrom->translate.y, target.translate.y, t) };
        if (progress(TransitionScale, t))
            blended.scale = { lerp(m_styleTransitionFrom->scale.x, target.scale.x, t),
                lerp(m_styleTransitionFrom->scale.y, target.scale.y, t) };
        if (progress(TransitionRotate, t))
            blended.rotate = lerp(m_styleTransitionFrom->rotate, target.rotate, t);
        SetResolvedStyle(blended);
    }

    void UIElement::SetText(std::string)
    {
    }

    const std::string& UIElement::GetText() const
    {
        static const std::string empty;
        return empty;
    }

    bool UIElement::SetChecked(const bool checked)
    {
        if (m_type != UIElementType::Toggle)
            return false;
        if (m_checked == checked)
            return true;
        m_checked = checked;
        MarkPaintDirty();
        return true;
    }

    bool UIElement::TryGetCheckedValue(bool& outValue) const
    {
        if (m_type != UIElementType::Toggle)
            return false;
        outValue = m_checked;
        return true;
    }

    bool UIElement::TryGetNumberValue(float& outValue) const
    {
        (void)outValue;
        return false;
    }

    bool UIElement::TryGetEditableTextHook(std::string& outValue) const
    {
        (void)outValue;
        return false;
    }

    float UIElement::GetValue() const
    {
        // The control's answer wins when it has one. A Slider keeps its value in its own options now, so a reader
        // that kept a payload field would report a value nothing writes.
        float value = 0.0f;
        if (TryGetNumberValue(value))
            return value;
        return 0.0f;
    }

    bool UIElement::IsChecked() const
    {
        bool checked = false;
        if (TryGetCheckedValue(checked))
            return checked;
        return false;
    }

    void UIElement::SetSelected(const bool selected)
    {
        if (m_selected == selected)
            return;
        m_selected = selected;
        MarkPaintDirty();
        MarkStyleDirty();
    }

    void UIElement::SetExpanded(const bool expanded)
    {
        if (m_expanded == expanded)
            return;
        m_expanded = expanded;
        // Expanding changes what is laid out, not just what is painted: the children go from taking no space
        // to taking their own, so every row below this one moves.
        MarkLayoutDirty();
    }

    void UIElement::SetVisible(const bool visible)
    {
        if (CurrentStyle().visible == visible)
            return;
        ApplyAuthoredStyleChange([visible](UIStyle& style) { style.visible = visible; });
        MarkLayoutDirty();
    }

    void UIElement::SetEnabled(const bool enabled)
    {
        if (CurrentStyle().enabled == enabled)
            return;
        ApplyAuthoredStyleChange([enabled](UIStyle& style) { style.enabled = enabled; });
    }

    void UIElement::SetInteractive(const bool interactive)
    {
        if (CurrentStyle().interactive == interactive)
            return;
        ApplyAuthoredStyleChange([interactive](UIStyle& style)
        {
            style.interactive = interactive;
            style.interactiveSpecified = true;
        });
        m_focusable = interactive;
    }

    void UIElement::SetOpacity(const float opacity)
    {
        const float clamped = std::clamp(opacity, 0.0f, 1.0f);
        if (std::abs(CurrentStyle().opacity - clamped) <= 0.00001f)
            return;
        ApplyAuthoredStyleChange([clamped](UIStyle& style) { style.opacity = clamped; });
    }

    void UIElement::SetRenderEffect(const NLS::UI::UIRenderEffect& effect)
    {
        if (std::memcmp(&m_renderEffect, &effect, sizeof(effect)) == 0)
            return;
        m_renderEffect = effect;
        MarkPaintDirty();
    }

    void UIElement::SetColor(const NLS::Maths::Color color)
    {
        if (CurrentStyle().color == color)
            return;
        ApplyAuthoredStyleChange([color](UIStyle& style)
        {
            style.color = color;
            style.colorSpecified = true;
        });
    }

    void UIElement::SetBackgroundColor(const NLS::Maths::Color color)
    {
        if (CurrentStyle().backgroundColor.r == color.r && CurrentStyle().backgroundColor.g == color.g &&
            CurrentStyle().backgroundColor.b == color.b && CurrentStyle().backgroundColor.a == color.a)
            return;
        ApplyAuthoredStyleChange([color](UIStyle& style) { style.backgroundColor = color; });
    }

    void UIElement::SetCornerRadius(const float radius)
    {
        const float clamped = (std::max)(0.0f, radius);
        if (CurrentStyle().cornerRadius == clamped)
            return;
        ApplyAuthoredStyleChange([clamped](UIStyle& style) { style.cornerRadius = clamped; });
    }

    void UIElement::SetInvalid(const bool invalid)
    {
        if (m_invalid == invalid)
            return;
        m_invalid = invalid;
        MarkPaintDirty();
        MarkStyleDirty();
    }

    void UIElement::SetHovered(const bool hovered)
    {
        if (m_hovered == hovered)
            return;
        m_hovered = hovered;
        MarkPaintDirty();
        MarkStyleDirty();
    }

    void UIElement::SetPressed(const bool pressed)
    {
        if (m_pressed == pressed)
            return;
        m_pressed = pressed;
        MarkPaintDirty();
        MarkStyleDirty();
    }

    void UIElement::SetFocused(const bool focused)
    {
        if (m_focused == focused)
            return;
        m_focused = focused;
        MarkPaintDirty();
        MarkStyleDirty();
    }

    uint32_t UIElement::GetStateMask() const
    {
        uint32_t mask = 0u;
        if (m_hovered) mask |= 1u << 0u;
        if (m_pressed) mask |= 1u << 1u;
        if (m_focused) mask |= 1u << 2u;
        // 's :disabled matches a disabled element AND everything under it. The element's own `enabled` flag is
        // only half the answer, so the selector mask uses the inherited question.
        if (!IsElementEffectivelyEnabled(*this)) mask |= 1u << 3u;
        if (IsChecked()) mask |= 1u << 4u;
        if (m_selected) mask |= 1u << 5u;
        if (m_invalid) mask |= 1u << 6u;
        return mask;
    }

    void UIElement::SetFont(const uint64_t fontAssetId, const uint16_t pixelSize)
    {
        const auto normalizedSize = std::max<uint16_t>(1u, pixelSize);
        if (m_fontAssetId == fontAssetId && m_fontPixelSize == normalizedSize)
            return;
        m_fontAssetId = fontAssetId;
        m_fontPixelSize = normalizedSize;
        MarkLayoutDirty();
        MarkPaintDirty();
    }

    void UIElement::SetScrollOffset(const NLS::Maths::Vector2 offset)
    {
        const NLS::Maths::Vector2 clamped { std::max(0.0f, offset.x), std::max(0.0f, offset.y) };
        if (m_scrollOffset == clamped)
            return;
        m_scrollOffset = clamped;
        MarkLayoutDirty();
        MarkPaintDirty();
    }

    void UIElement::ClearDirtyFlags()
    {
        m_layoutDirty = false;
        m_paintDirty = false;
        m_subtreePaintDirty = false;
        for (auto& child : m_children)
            child->ClearDirtyFlags();
    }

    void UIElement::MarkStyleDirty()
    {
        m_localStyleDirty = true;
        MarkStylePathDirty();
    }

    void UIElement::MarkStylePathDirty()
    {
        for (auto* node = this; node && !node->m_styleDirty; node = node->m_parent)
            node->m_styleDirty = true;
    }

    void UIElement::ClearStyleDirtyFlags()
    {
        if (!m_styleDirty)
            return;
        m_styleDirty = false;
        m_localStyleDirty = false;
        for (auto& child : m_children)
            child->ClearStyleDirtyFlags();
    }

    bool UIElement::HasActiveStyleTransition() const
    {
        if (m_styleTransitionFrom != nullptr)
            return true;
        for (const auto& child : m_children)
        {
            if (child && child->HasActiveStyleTransition())
                return true;
        }
        return false;
    }

    bool UIElement::SubtreeHasTimeBasedPaint() const
    {
        if (HasTimeBasedPaint())
            return true;
        for (const auto& child : m_children)
        {
            if (child && child->SubtreeHasTimeBasedPaint())
                return true;
        }
        return false;
    }

    bool UIElement::SubtreeCanPaintFromTime() const
    {
        if (CanPaintFromTime())
            return true;
        for (const auto& child : m_children)
        {
            if (child && child->SubtreeCanPaintFromTime())
                return true;
        }
        return false;
    }

    void UIElement::DisableSubtreeCacheOnAncestors()
    {
        for (UIElement* element = this; element != nullptr; element = element->m_parent)
            element->SetSubtreePaintCacheEnabled(false);
    }

    uint32_t UIElement::CountDirtyNodes() const
    {
        uint32_t count = (m_layoutDirty || m_paintDirty || m_subtreePaintDirty) ? 1u : 0u;
        for (const auto& child : m_children)
        {
            if (child)
                count += child->CountDirtyNodes();
        }
        return count;
    }

    // ---- Control extension hooks ------------------------------------------------
    //
    // The defaults are a plain container's answers. That is deliberate rather than a placeholder: a UIElement that
    // overrides nothing has to be a usable layout container, because most of a UI is containers and a tree built
    // entirely from subclasses would need one for every nesting.

    void UIElement::OnDefaultAction(UIEvent& event)
    {
        if ((event.type == UIEventType::Submit || event.type == UIEventType::Click) &&
            m_type == UIElementType::Toggle)
        {
            if (event.type == UIEventType::Submit)
            {
                UIEvent click = event;
                click.type = UIEventType::Click;
                click.phase = UIEventPhase::Target;
                click.target = this;
                click.currentTarget = this;
                click.consumed = false;
                click.defaultPrevented = false;
                click.propagationStopped = false;
                InvokeEventListeners(click, true);
                InvokeEventListeners(click, false);
                if (click.defaultPrevented)
                {
                    event.consumed = true;
                    return;
                }
            }
            SetChecked(!IsChecked());
            UIEvent changed = event;
            changed.type = UIEventType::ValueChanged;
            changed.target = this;
            changed.currentTarget = this;
            changed.phase = UIEventPhase::Target;
            changed.consumed = false;
            changed.defaultPrevented = false;
            changed.propagationStopped = false;
            InvokeEventListeners(changed, true);
            InvokeEventListeners(changed, false);
            event.consumed = true;
            return;
        }
        // Plain elements have no default action; interactive controls override this and define their own.
        (void)event;
    }

    bool UIElement::ShouldRevealChildren() const
    {
        // A container shows what it owns whenever it is visible itself. A collapsed tree row is the case where that is
        // not true, and it is expressed by overriding this: TreeNode returns its expansion state. The type check that
        // used to live here meant a subclass could not be a tree row and a tree row could not be anything else.
        return true;
    }

    NLS::Maths::Vector2 UIElement::MeasureContent(const NLS::Maths::Vector2 availableContentSize) const
    {
        // Zero means "the layout decides this axis, from the children or from an explicit size". A container has no
        // content of its own, so this is the right answer for it; a control that has intrinsic size -- a label whose
        // text is 40px wide, an image whose texture is 64x64 -- overrides this and says so.
        //
        // `availableContentSize` goes unused by the default, which is not an oversight: a subclass that fits itself
        // into the space it is given (text wrapping, an image scaled to fit) is exactly the case this parameter
        // exists for.
        (void)availableContentSize;
        return {};
    }

    void UIElement::OnPaint(UiPaintContext& context) const
    {
        (void)context;
        // Nothing by default. Shared background, clip and depth are painted by the traversal.
    }

    bool UIElement::ShouldTakeFocus() const
    {
        // A container does not take focus by being clicked. The old answer came from the same nine-way type list that
        // decided interactivity; a subclass that wants focus says so itself.
        return CurrentStyle().interactive;
    }

    bool UIElement::AcceptsTextInput() const
    {
        // Appending or inserting characters is not something a container does. A control that wants typing overrides
        // this and says so, rather than being recognised by a type tag the router down the call stack cannot see past.
        return false;
    }

    NLS::Maths::Vector2 UIElement::Measure(const NLS::Maths::Vector2 availableSize)
    {
        if (!IsVisible())
        {
            m_measuredSize = {};
            return m_measuredSize;
        }

        const NLS::Maths::Vector2 innerAvailable {
            std::max(0.0f, availableSize.x - m_layout.padding.x * 2.0f),
            std::max(0.0f, availableSize.y - m_layout.padding.y * 2.0f) };
        float width = m_layout.size.x > 0.0f ? m_layout.size.x : 0.0f;
        float height = m_layout.size.y > 0.0f ? m_layout.size.y : 0.0f;

        if (!m_children.empty())
        {
            float contentWidth = 0.0f;
            float contentHeight = 0.0f;
            if (m_layout.mode == UILayoutMode::Stack || m_layout.mode == UILayoutMode::Flex ||
                m_layout.mode == UILayoutMode::Scroll)
            {
                for (const auto& child : m_children)
                {
                    if (!child)
                        continue;
                    const auto childSize = child->Measure(innerAvailable);
                    const auto marginX = child->m_layout.margin.x * 2.0f;
                    const auto marginY = child->m_layout.margin.y * 2.0f;
                    if (m_layout.direction == UIStackDirection::Horizontal)
                    {
                        contentWidth += childSize.x + marginX;
                        contentHeight = std::max(contentHeight, childSize.y + marginY);
                    }
                    else
                    {
                        contentHeight += childSize.y + marginY;
                        contentWidth = std::max(contentWidth, childSize.x + marginX);
                    }
                }
                const auto childCount = m_children.size();
                if (childCount > 1u)
                {
                    if (m_layout.direction == UIStackDirection::Horizontal)
                        contentWidth += m_layout.spacing * static_cast<float>(childCount - 1u);
                    else
                        contentHeight += m_layout.spacing * static_cast<float>(childCount - 1u);
                }
            }
            else if (m_layout.mode == UILayoutMode::Grid)
            {
                const auto columns = std::max(1u, m_layout.gridColumns);
                const auto rows = (m_children.size() + columns - 1u) / columns;
                float maxChildHeight = 0.0f;
                for (const auto& child : m_children)
                {
                    if (child)
                        maxChildHeight = std::max(maxChildHeight, child->Measure(innerAvailable).y);
                }
                // The width is the sum of the resolved columns rather than `columns * widest child`: with fixed and
                // proportional columns those are different numbers, and the sum is the one the arrange pass will use.
                const auto columnWidths = ResolveGridColumns(m_layout, innerAvailable.x);
                float totalWidth = 0.0f;
                for (const auto width : columnWidths)
                    totalWidth += width;
                contentWidth = totalWidth;
                contentHeight = maxChildHeight * static_cast<float>(rows);
            }
            else
            {
                for (const auto& child : m_children)
                {
                    if (child)
                    {
                        const auto childSize = child->Measure(innerAvailable);
                        contentWidth = std::max(contentWidth, childSize.x);
                        contentHeight = std::max(contentHeight, childSize.y);
                    }
                }
            }

            if (width <= 0.0f)
                width = contentWidth + m_layout.padding.x * 2.0f;
            if (height <= 0.0f)
                height = contentHeight + m_layout.padding.y * 2.0f;
        }

        // The control's own intrinsic size, if it has one, before the built-in type cases below.
        //
        // Asked after the children have been measured, because a container's content size is its children's and a
        // control's is its own text or texture -- a subclass that is both (a scrolling list with a heading) sees the
        // child measurement through the base and adds its own on top.
        //
        // Only consulted when the layout has not already fixed the axis: an explicit size is the author's decision
        // and outranks whatever the content would have asked for. That ordering is why this sits here rather than
        // inside the switch, where it would have to repeat the condition.
        if (width <= 0.0f || height <= 0.0f)
        {
            const auto contentSize = MeasureContent(innerAvailable);
            if (width <= 0.0f && contentSize.x > 0.0f)
                width = contentSize.x + m_layout.padding.x * 2.0f;
            if (height <= 0.0f && contentSize.y > 0.0f)
                height = contentSize.y + m_layout.padding.y * 2.0f;
        }

        if (width <= 0.0f)
            width = innerAvailable.x;
        if (height <= 0.0f)
            height = innerAvailable.y;
        if (m_layout.aspectRatio > 0.0f)
        {
            if (m_layout.size.x > 0.0f && m_layout.size.y <= 0.0f)
                height = width / m_layout.aspectRatio;
            else if (m_layout.size.y > 0.0f && m_layout.size.x <= 0.0f)
                width = height * m_layout.aspectRatio;
        }
        m_measuredSize = {
            ClampDimension(width, m_layout.minSize.x, m_layout.maxSize.x),
            ClampDimension(height, m_layout.minSize.y, m_layout.maxSize.y) };
        m_layoutDirty = false;
        return m_measuredSize;
    }


    std::vector<size_t> UIElement::ChildPaintOrder() const
    {
        // Document order is the overwhelmingly common case, and it is also the order the child list already has.
        // An empty result therefore means "use the list as it is": that keeps an untouched tree from paying an
        // allocation on every frame just to be told nothing moved.
        const bool hasExplicitOrder = std::any_of(m_children.begin(), m_children.end(),
            [](const std::unique_ptr<UIElement>& child)
            {
                return child && child->CurrentStyle().zIndex != 0;
            });
        if (!hasExplicitOrder)
            return {};

        std::vector<size_t> order(m_children.size());
        for (size_t index = 0u; index < order.size(); ++index)
            order[index] = index;
        std::stable_sort(order.begin(), order.end(),
            [this](const size_t left, const size_t right)
            {
                const int32_t leftZ = m_children[left] ? m_children[left]->CurrentStyle().zIndex : 0;
                const int32_t rightZ = m_children[right] ? m_children[right]->CurrentStyle().zIndex : 0;
                return leftZ < rightZ;
            });
        return order;
    }

    UIElement* UIElement::HitTest(const NLS::Maths::Vector2 point)
    {
        if (!IsVisible() || !CurrentStyle().enabled || !ContainsPoint(m_layoutRect, point))
            return nullptr;
        // A collapsed node cannot be clicked through: its children are not painted, so a press landing on one would
        // act on something the user cannot see. The node itself is still hit, which is what expands it again.
        if (AreChildrenRevealed())
        {
            // A child's rect is relative to THIS element, so the point has to be re-expressed in the child's space:
            // subtract the parent's own origin. Passing the same point down was only correct while every parent sat
            // at the origin, which for a nested menu or a docked panel is never. A child under a parent at (20,20)
            // was tested against absolute coordinates from a rect measured relative to its parent, so it could
            // never be hit -- the hover never landed, and a click on it went to whatever was behind.
            NLS::Maths::Vector2 localPoint{ point.x - m_layoutRect.x, point.y - m_layoutRect.y };
            if (m_layout.mode == UILayoutMode::Scroll)
            {
                // Painted content is translated opposite the scroll offset. Convert the pointer back into content
                // space before testing children, while the viewport check above stays fixed.
                localPoint.x += m_scrollOffset.x;
                localPoint.y += m_scrollOffset.y;
            }
            // Hit testing walks the paint order backwards: whatever painted last is on top and must be hit first.
            const auto paintOrder = ChildPaintOrder();
            if (paintOrder.empty())
            {
                for (auto iterator = m_children.rbegin(); iterator != m_children.rend(); ++iterator)
                {
                    if (*iterator)
                    {
                        if (auto* hit = (*iterator)->HitTest(localPoint))
                            return hit;
                    }
                }
            }
            else
            {
                for (auto iterator = paintOrder.rbegin(); iterator != paintOrder.rend(); ++iterator)
                {
                    auto& child = m_children[*iterator];
                    if (child)
                    {
                        if (auto* hit = child->HitTest(localPoint))
                            return hit;
                    }
                }
            }
        }
        const bool intrinsicControl = m_type == UIElementType::Button ||
            m_type == UIElementType::Toggle || m_type == UIElementType::Slider ||
            m_type == UIElementType::TextField || m_type == UIElementType::Dropdown ||
            m_type == UIElementType::RepeatButton;
        return (CurrentStyle().interactive || intrinsicControl) && m_pickingMode == UIPickingMode::Position &&
            AcceptsLocalPick({point.x - m_layoutRect.x, point.y - m_layoutRect.y}) ? this : nullptr;
    }

    const UIElement* UIElement::HitTest(const NLS::Maths::Vector2 point) const
    {
        return const_cast<UIElement*>(this)->HitTest(point);
    }

    UIEventCallbackHandle UIElement::AddEventCallback(const UIEventClass eventClass, UIEventCallback callback, const bool capture)
    {
        if (!m_eventCallbacks)
            m_eventCallbacks = std::make_unique<EventCallbackRegistry>();
        return m_eventCallbacks->Add(eventClass, std::move(callback), capture);
    }

    bool UIElement::RemoveEventCallback(const UIEventCallbackHandle handle)
    {
        return m_eventCallbacks != nullptr && m_eventCallbacks->Remove(handle);
    }

    void UIElement::InvokeEventCallbacks(EventBase& event, const bool capture)
    {
        if (m_eventCallbacks)
            m_eventCallbacks->Invoke(*this, event, capture);
    }

    UIEventListenerHandle UIElement::AddEventListener(
        const UIEventType type,
        EventHandler handler,
        const bool capture)
    {
        return m_events.Add(type, std::move(handler), capture);
    }

    bool UIElement::RemoveEventListener(const UIEventListenerHandle handle)
    {
        return m_events.Remove(handle);
    }

    void UIElement::InvokeEventListeners(UIEvent& event, const bool capture)
    {
        m_events.Invoke(*this, event, capture);
    }


    bool UIElement::HandleWheel(double)
    {
        return false;
    }

    void UIElement::PerformDefaultAction(UIEvent& event)
    {
        if (!CurrentStyle().enabled || !IsVisibleInHierarchy())
            return;

        OnDefaultAction(event);
    }

    void UIElement::BuildDrawSnapshot(NLS::UI::UIDrawSnapshot& snapshot) const
    {
        BuildDrawSnapshot(snapshot, UIPaintSchedule::Auto);
    }

    void UIElement::BuildDrawSnapshot(NLS::UI::UIDrawSnapshot& snapshot, const UIPaintSchedule schedule) const
    {
        UiPaintContext context(snapshot);
        context.SetParallelSplitBudget(PaintSplitBudget(schedule));
        BuildDrawSnapshotInternal(context);
    }

    void UIElement::BuildDrawSnapshot(
        NLS::UI::UIDrawSnapshot& snapshot,
        const NLS::Maths::Vector2 canvasOrigin,
        const float canvasZoom) const
    {
        BuildDrawSnapshot(snapshot, canvasOrigin, canvasZoom, UIPaintSchedule::Auto);
    }

    void UIElement::BuildDrawSnapshot(
        NLS::UI::UIDrawSnapshot& snapshot,
        const NLS::Maths::Vector2 canvasOrigin,
        const float canvasZoom,
        const UIPaintSchedule schedule) const
    {
        UiPaintContext context(snapshot);
        context.SetParallelSplitBudget(PaintSplitBudget(schedule));

        // The root of a transformed subtree is painted with the transform, and every descendant inherits it. Setting
        // it here rather than inside BuildDrawSnapshotInternal is what keeps that function unaware of canvases: it
        // reads a context, and the context says where the element's coordinates live.
        UiPaintContext::Transform transform;
        transform.origin = canvasOrigin;
        // A zoom of zero or below would collapse every coordinate to the origin, which paints a graph as a single
        // point. Substituting one keeps the frame drawable and says in one place what a caller may not do, rather
        // than making it thirty-nine divisions by zero.
        transform.zoom = canvasZoom > 0.0f ? canvasZoom : 1.0f;

        context.SetActiveTransform(transform);
        BuildDrawSnapshotInternal(context);
    }

    namespace
    {
        uint64_t MixPaintMaskSignature(uint64_t hash, const uint64_t value)
        {
            hash ^= value;
            hash *= 1099511628211ull;
            return hash;
        }

        uint64_t MixPaintMaskSignatureFloat(uint64_t hash, const float value)
        {
            uint32_t bits = 0u;
            std::memcpy(&bits, &value, sizeof(bits));
            return MixPaintMaskSignature(hash, bits);
        }

        uint64_t ComputePaintMaskSignature(const NLS::UI::UIDrawSnapshot& snapshot,
            const uint32_t stackIndex)
        {
            if (stackIndex == NLS::UI::UIMaskStackNone || stackIndex >= snapshot.maskStacks.size())
                return 0u;
            uint64_t hash = 1469598103934665603ull;
            const auto& stack = snapshot.maskStacks[stackIndex];
            hash = MixPaintMaskSignature(hash, stack.layerIndices.size());
            for (const uint32_t layerIndex : stack.layerIndices)
            {
                if (layerIndex >= snapshot.maskLayers.size())
                    continue;
                const auto& layer = snapshot.maskLayers[layerIndex];
                hash = MixPaintMaskSignature(hash, static_cast<uint64_t>(layer.kind));
                hash = MixPaintMaskSignatureFloat(hash, layer.rect.left);
                hash = MixPaintMaskSignatureFloat(hash, layer.rect.top);
                hash = MixPaintMaskSignatureFloat(hash, layer.rect.right);
                hash = MixPaintMaskSignatureFloat(hash, layer.rect.bottom);
                hash = MixPaintMaskSignatureFloat(hash, layer.cornerRadii.x);
                hash = MixPaintMaskSignatureFloat(hash, layer.cornerRadii.y);
                hash = MixPaintMaskSignatureFloat(hash, layer.cornerRadii.z);
                hash = MixPaintMaskSignatureFloat(hash, layer.cornerRadii.w);
                hash = MixPaintMaskSignatureFloat(hash, layer.softness);
                hash = MixPaintMaskSignature(hash, static_cast<uint64_t>(layer.inverted));
                hash = MixPaintMaskSignature(hash, layer.stencilDepth);
            }
            return hash;
        }
    }

    UIElement::UIPaintBlockKey UIElement::BuildPaintBlockKey(const UiPaintContext& context,
        const NLS::Maths::Rect& surfaceRect, const UITransform2D& cumulativeTransform) const
    {
        UIPaintBlockKey key;
        if (const auto* inheritedClip = context.GetInheritedClip())
        {
            key.inheritedClip = *inheritedClip;
            key.hasInheritedClip = true;
        }
        key.layoutOrigin = context.GetLayoutOrigin();
        key.inheritedOpacity = context.GetInheritedOpacity();
        key.inheritedTransform = cumulativeTransform;
        if (const auto* transform = context.GetTransform())
        {
            key.activeTransform = *transform;
            key.hasActiveTransform = true;
        }
        key.surfaceRect = surfaceRect;
        key.depth = context.GetDepth();
        key.maskStackIndex = context.GetMaskStackIndex();
        key.stencilLayerCount = context.GetStencilLayerCount();
        key.maskSignature = ComputePaintMaskSignature(context.Snapshot(), key.maskStackIndex);
        key.paintVersion = m_paintVersion;
        return key;
    }

    bool UIElement::CanReuseOwnPaint(const UIPaintBlockKey& key) const
    {
        return m_hasPaintBlock && m_paintBlock != nullptr && m_paintBlockKey == key;
    }

    void UIElement::AppendOwnPaintBlock(NLS::UI::UIDrawSnapshot& snapshot) const
    {
        if (m_paintBlock == nullptr)
            return;
        const auto& block = *m_paintBlock;
        const auto vertexBase = static_cast<uint32_t>(snapshot.vertices.size());
        const auto indexBase = static_cast<uint32_t>(snapshot.indices.size());
        const auto batchBase = static_cast<uint32_t>(snapshot.batches.size());

        std::vector<uint32_t> clipRemap(block.clips.size(), NLS::UI::UIClipIndexNone);
        for (size_t clipIndex = 0u; clipIndex < block.clips.size(); ++clipIndex)
        {
            const auto& clip = block.clips[clipIndex];
            uint32_t mapped = NLS::UI::UIClipIndexNone;
            for (size_t existing = 0u; existing < snapshot.clips.size(); ++existing)
            {
                const auto& candidate = snapshot.clips[existing];
                if (candidate.left == clip.left && candidate.top == clip.top &&
                    candidate.right == clip.right && candidate.bottom == clip.bottom)
                {
                    mapped = static_cast<uint32_t>(existing);
                    break;
                }
            }
            if (mapped == NLS::UI::UIClipIndexNone)
            {
                mapped = static_cast<uint32_t>(snapshot.clips.size());
                snapshot.clips.push_back(clip);
            }
            clipRemap[clipIndex] = mapped;
        }

        // Re-intern the inherited mask stack into this snapshot. Its indices are frame-local; the block's batches
        // must point at the stack this frame's mask elements produced.
        uint32_t remappedMaskStack = NLS::UI::UIMaskStackNone;
        if (!block.inheritedMaskLayers.empty())
        {
            const auto sameLayer = [](const NLS::UI::UIDrawMaskLayer& left,
                const NLS::UI::UIDrawMaskLayer& right)
            {
                return left.kind == right.kind &&
                    left.rect.left == right.rect.left && left.rect.top == right.rect.top &&
                    left.rect.right == right.rect.right && left.rect.bottom == right.rect.bottom &&
                    left.cornerRadii.x == right.cornerRadii.x &&
                    left.cornerRadii.y == right.cornerRadii.y &&
                    left.cornerRadii.z == right.cornerRadii.z &&
                    left.cornerRadii.w == right.cornerRadii.w &&
                    left.softness == right.softness && left.inverted == right.inverted &&
                    left.stencilDepth == right.stencilDepth;
            };
            std::vector<uint32_t> layerIndices;
            layerIndices.reserve(block.inheritedMaskLayers.size());
            for (const auto& layer : block.inheritedMaskLayers)
            {
                uint32_t layerIndex = NLS::UI::UIMaskStackNone;
                for (size_t existing = 0u; existing < snapshot.maskLayers.size(); ++existing)
                {
                    if (sameLayer(snapshot.maskLayers[existing], layer))
                    {
                        layerIndex = static_cast<uint32_t>(existing);
                        break;
                    }
                }
                if (layerIndex == NLS::UI::UIMaskStackNone)
                    layerIndex = snapshot.AddMaskLayer(layer);
                layerIndices.push_back(layerIndex);
            }
            remappedMaskStack = snapshot.InternMaskStack(layerIndices.data(),
                static_cast<uint32_t>(layerIndices.size()));
        }

        snapshot.vertices.insert(snapshot.vertices.end(), block.vertices.begin(), block.vertices.end());
        snapshot.indices.insert(snapshot.indices.end(), block.indices.begin(), block.indices.end());
        for (auto batch : block.batches)
        {
            batch.firstVertex += vertexBase;
            batch.firstIndex += indexBase;
            if (batch.clipIndex != NLS::UI::UIClipIndexNone && batch.clipIndex < clipRemap.size())
                batch.clipIndex = clipRemap[batch.clipIndex];
            if (batch.maskStackIndex != NLS::UI::UIMaskStackNone)
                batch.maskStackIndex = remappedMaskStack;
            snapshot.batches.push_back(batch);
        }
        for (auto run : block.textRuns)
        {
            run.batchAnchor += batchBase;
            if (run.clipIndex != NLS::UI::UIClipIndexNone && run.clipIndex < clipRemap.size())
                run.clipIndex = clipRemap[run.clipIndex];
            if (run.maskStackIndex != NLS::UI::UIMaskStackNone)
                run.maskStackIndex = remappedMaskStack;
            snapshot.textRuns.push_back(std::move(run));
        }

        snapshot.diagnostics.batchCount = static_cast<uint32_t>(snapshot.batches.size());
        snapshot.diagnostics.clipCount = static_cast<uint32_t>(snapshot.clips.size());
        snapshot.diagnostics.textRunCount = static_cast<uint32_t>(snapshot.textRuns.size());
        snapshot.diagnostics.uploadedVertexBytes =
            static_cast<uint64_t>(snapshot.vertices.size()) * sizeof(NLS::UI::UIDrawVertex);
        snapshot.diagnostics.uploadedIndexBytes =
            static_cast<uint64_t>(snapshot.indices.size()) * sizeof(uint32_t);
        ++snapshot.diagnostics.paintBlockHitCount;
    }

    bool UIElement::StoreOwnPaintBlock(const NLS::UI::UIDrawSnapshot& snapshot, const size_t firstBatch,
        const size_t firstVertex, const size_t firstIndex, const size_t firstClip,
        const size_t firstTextRun, UIPaintBlockKey key) const
    {
        auto block = std::make_unique<UIPaintBlock>();

        if (key.maskStackIndex != NLS::UI::UIMaskStackNone)
        {
            if (key.maskStackIndex >= snapshot.maskStacks.size())
                return false;
            for (const uint32_t layerIndex : snapshot.maskStacks[key.maskStackIndex].layerIndices)
            {
                if (layerIndex >= snapshot.maskLayers.size())
                    return false;
                block->inheritedMaskLayers.push_back(snapshot.maskLayers[layerIndex]);
            }
        }

        // The element's clip may deduplicate to an entry added by an ancestor or an earlier sibling. Include every
        // referenced clip from that base so the block is self-contained and can remap by value on reuse.
        size_t clipBase = firstClip;
        for (size_t index = firstBatch; index < snapshot.batches.size(); ++index)
        {
            const auto clipIndex = snapshot.batches[index].clipIndex;
            if (clipIndex != NLS::UI::UIClipIndexNone && clipIndex < clipBase)
                clipBase = clipIndex;
        }
        for (size_t index = firstTextRun; index < snapshot.textRuns.size(); ++index)
        {
            const auto clipIndex = snapshot.textRuns[index].clipIndex;
            if (clipIndex != NLS::UI::UIClipIndexNone && clipIndex < clipBase)
                clipBase = clipIndex;
        }

        block->vertices.assign(
            snapshot.vertices.begin() + static_cast<std::ptrdiff_t>(firstVertex), snapshot.vertices.end());
        block->indices.assign(
            snapshot.indices.begin() + static_cast<std::ptrdiff_t>(firstIndex), snapshot.indices.end());
        block->clips.assign(
            snapshot.clips.begin() + static_cast<std::ptrdiff_t>(clipBase), snapshot.clips.end());

        block->batches.reserve(snapshot.batches.size() - firstBatch);
        for (size_t index = firstBatch; index < snapshot.batches.size(); ++index)
        {
            auto batch = snapshot.batches[index];
            if (batch.stencilWriteRef != 0u || batch.stencilClear)
                return false;
            if (batch.maskStackIndex != NLS::UI::UIMaskStackNone &&
                batch.maskStackIndex != key.maskStackIndex)
            {
                return false;
            }
            if (batch.clipIndex != NLS::UI::UIClipIndexNone)
            {
                if (batch.clipIndex < clipBase || batch.firstVertex < firstVertex || batch.firstIndex < firstIndex)
                    return false;
                batch.clipIndex -= static_cast<uint32_t>(clipBase);
            }
            batch.firstVertex -= static_cast<uint32_t>(firstVertex);
            batch.firstIndex -= static_cast<uint32_t>(firstIndex);
            block->batches.push_back(batch);
        }

        block->textRuns.reserve(snapshot.textRuns.size() - firstTextRun);
        for (size_t index = firstTextRun; index < snapshot.textRuns.size(); ++index)
        {
            auto run = snapshot.textRuns[index];
            if (run.maskStackIndex != NLS::UI::UIMaskStackNone &&
                run.maskStackIndex != key.maskStackIndex)
            {
                return false;
            }
            if (run.clipIndex != NLS::UI::UIClipIndexNone)
            {
                if (run.clipIndex < clipBase)
                    return false;
                run.clipIndex -= static_cast<uint32_t>(clipBase);
            }
            if (run.batchAnchor < firstBatch)
                return false;
            run.batchAnchor -= static_cast<uint32_t>(firstBatch);
            block->textRuns.push_back(std::move(run));
        }

        m_paintBlock = std::move(block);
        m_paintBlockKey = key;
        m_hasPaintBlock = true;
        return true;
    }

    void UIElement::SetSubtreePaintCacheEnabled(const bool enabled)
    {
        if (m_subtreePaintCacheEnabled == enabled)
            return;
        m_subtreePaintCacheEnabled = enabled;
        if (!enabled)
        {
            m_hasSubtreeBlock = false;
            m_subtreeBlock.reset();
        }
    }

    void UIElement::AppendSubtreeBlock(NLS::UI::UIDrawSnapshot& snapshot) const
    {
        if (m_subtreeBlock == nullptr)
            return;
        NLS::UI::UIDrawSnapshot copy = m_subtreeBlock->snapshot;
        MergeDrawSnapshots(snapshot, std::move(copy));
        ++snapshot.diagnostics.subtreeBlockHitCount;
        snapshot.diagnostics.subtreeBlockSkippedNodeCount += m_subtreeBlock->nodeCount;
        snapshot.diagnostics.parallelPaintJobCount += m_subtreeBlock->parallelPaintJobCount;
    }

    bool UIElement::StoreSubtreeBlock(const NLS::UI::UIDrawSnapshot& snapshot, const size_t firstBatch,
        const size_t firstVertex, const size_t firstIndex, const size_t firstClip,
        const size_t firstTextRun, const size_t firstMaskLayer, const size_t firstMaskStack,
        const uint32_t initialNodeCount, const uint32_t initialVisibleNodeCount,
        const uint32_t initialParallelJobCount, UIPaintBlockKey key) const
    {
        UISubtreeBlock block;
        auto& output = block.snapshot;

        size_t clipBase = firstClip;
        size_t maskLayerBase = firstMaskLayer;
        for (size_t index = firstBatch; index < snapshot.batches.size(); ++index)
        {
            const auto& batch = snapshot.batches[index];
            if (batch.clipIndex != NLS::UI::UIClipIndexNone && batch.clipIndex < clipBase)
                clipBase = batch.clipIndex;
        }
        for (size_t index = firstTextRun; index < snapshot.textRuns.size(); ++index)
        {
            const auto clipIndex = snapshot.textRuns[index].clipIndex;
            if (clipIndex != NLS::UI::UIClipIndexNone && clipIndex < clipBase)
                clipBase = clipIndex;
        }
        for (size_t index = firstMaskStack; index < snapshot.maskStacks.size(); ++index)
        {
            for (const uint32_t layerIndex : snapshot.maskStacks[index].layerIndices)
            {
                if (layerIndex < maskLayerBase)
                    maskLayerBase = layerIndex;
            }
        }

        output.vertices.assign(
            snapshot.vertices.begin() + static_cast<std::ptrdiff_t>(firstVertex), snapshot.vertices.end());
        output.indices.assign(
            snapshot.indices.begin() + static_cast<std::ptrdiff_t>(firstIndex), snapshot.indices.end());
        output.clips.assign(
            snapshot.clips.begin() + static_cast<std::ptrdiff_t>(clipBase), snapshot.clips.end());
        output.maskLayers.assign(
            snapshot.maskLayers.begin() + static_cast<std::ptrdiff_t>(maskLayerBase), snapshot.maskLayers.end());
        output.maskStacks.reserve(snapshot.maskStacks.size() - firstMaskStack);
        for (size_t index = firstMaskStack; index < snapshot.maskStacks.size(); ++index)
        {
            NLS::UI::UIDrawMaskStack stack = snapshot.maskStacks[index];
            for (auto& layerIndex : stack.layerIndices)
            {
                if (layerIndex < maskLayerBase)
                    return false;
                layerIndex -= static_cast<uint32_t>(maskLayerBase);
            }
            output.maskStacks.push_back(std::move(stack));
        }

        output.batches.reserve(snapshot.batches.size() - firstBatch);
        for (size_t index = firstBatch; index < snapshot.batches.size(); ++index)
        {
            auto batch = snapshot.batches[index];
            if (batch.clipIndex != NLS::UI::UIClipIndexNone)
            {
                if (batch.clipIndex < clipBase || batch.firstVertex < firstVertex || batch.firstIndex < firstIndex)
                    return false;
                batch.clipIndex -= static_cast<uint32_t>(clipBase);
            }
            if (batch.maskStackIndex != NLS::UI::UIMaskStackNone)
            {
                if (batch.maskStackIndex < firstMaskStack)
                    return false;
                batch.maskStackIndex -= static_cast<uint32_t>(firstMaskStack);
            }
            batch.firstVertex -= static_cast<uint32_t>(firstVertex);
            batch.firstIndex -= static_cast<uint32_t>(firstIndex);
            output.batches.push_back(batch);
        }

        output.textRuns.reserve(snapshot.textRuns.size() - firstTextRun);
        for (size_t index = firstTextRun; index < snapshot.textRuns.size(); ++index)
        {
            auto run = snapshot.textRuns[index];
            if (run.clipIndex != NLS::UI::UIClipIndexNone)
            {
                if (run.clipIndex < clipBase)
                    return false;
                run.clipIndex -= static_cast<uint32_t>(clipBase);
            }
            if (run.maskStackIndex != NLS::UI::UIMaskStackNone)
            {
                if (run.maskStackIndex < firstMaskStack)
                    return false;
                run.maskStackIndex -= static_cast<uint32_t>(firstMaskStack);
            }
            if (run.batchAnchor < firstBatch)
                return false;
            run.batchAnchor -= static_cast<uint32_t>(firstBatch);
            output.textRuns.push_back(std::move(run));
        }

        output.diagnostics = {};
        output.diagnostics.nodeCount = snapshot.diagnostics.nodeCount - initialNodeCount;
        output.diagnostics.visibleNodeCount = snapshot.diagnostics.visibleNodeCount - initialVisibleNodeCount;
        output.diagnostics.batchCount = static_cast<uint32_t>(output.batches.size());
        output.diagnostics.clipCount = static_cast<uint32_t>(output.clips.size());
        output.diagnostics.textRunCount = static_cast<uint32_t>(output.textRuns.size());
        output.diagnostics.maskLayerCount = static_cast<uint32_t>(output.maskLayers.size());
        output.diagnostics.maskStackCount = static_cast<uint32_t>(output.maskStacks.size());
        output.diagnostics.uploadedVertexBytes =
            static_cast<uint64_t>(output.vertices.size()) * sizeof(NLS::UI::UIDrawVertex);
        output.diagnostics.uploadedIndexBytes =
            static_cast<uint64_t>(output.indices.size()) * sizeof(uint32_t);

        block.nodeCount = output.diagnostics.nodeCount;
        block.visibleNodeCount = output.diagnostics.visibleNodeCount;
        block.parallelPaintJobCount =
            snapshot.diagnostics.parallelPaintJobCount - initialParallelJobCount;
        m_subtreeBlock = std::make_unique<UISubtreeBlock>(std::move(block));
        m_subtreeBlockKey = key;
        m_hasSubtreeBlock = true;
        return true;
    }

    void UIElement::PaintShadowLayer(UiPaintContext& context, const NLS::Maths::Rect& bounds,
                                     const NLS::Maths::Color& color) const
    {
        const auto& style = CurrentStyle();
        auto radii = style.cornerRadii;
        if (radii.x <= 0.0f && radii.y <= 0.0f && radii.z <= 0.0f && radii.w <= 0.0f)
            radii = {style.cornerRadius, style.cornerRadius, style.cornerRadius, style.cornerRadius};
        const float expansion = (bounds.width - context.ToSurface(m_layoutRect).width) * 0.5f;
        const auto expanded = [expansion](float radius)
        {
            return radius > 0.0f ? (std::max)(0.0f, radius + expansion) : 0.0f;
        };
        radii = {expanded(radii.x), expanded(radii.y), expanded(radii.z), expanded(radii.w)};
        AddStyleBackground(context.Snapshot(), bounds, radii, ToArray(color), context.GetClipIndex(), context.GetDepth());
    }

    void UIElement::BuildDrawSnapshotInternal(UiPaintContext& context) const
    {
        auto& snapshot = context.Snapshot();
        snapshot.currentMaskStackIndex = context.GetMaskStackIndex();

        const size_t firstSubtreeVertex = snapshot.vertices.size();
        const size_t firstSubtreeIndex = snapshot.indices.size();
        const size_t firstSubtreeBatch = snapshot.batches.size();
        const size_t firstSubtreeClip = snapshot.clips.size();
        const size_t firstSubtreeTextRun = snapshot.textRuns.size();
        const size_t firstSubtreeMaskLayer = snapshot.maskLayers.size();
        const size_t firstSubtreeMaskStack = snapshot.maskStacks.size();
        const uint32_t initialNodeCount = snapshot.diagnostics.nodeCount;
        const uint32_t initialVisibleNodeCount = snapshot.diagnostics.visibleNodeCount;
        const uint32_t initialParallelJobCount = snapshot.diagnostics.parallelPaintJobCount;

        if (!IsVisible() || CurrentStyle().opacity <= 0.0f)
        {
            ++snapshot.diagnostics.nodeCount;
            return;
        }

        // The element's rectangle as it lands on the surface.
        //
        // Everything below paints from this rather than from m_layoutRect, and the two differ only when an ancestor
        // is a canvas with a view transform. Computed once per element: the alternative -- transforming each
        // coordinate at its use site -- would be thirty-nine chances to forget one, and a single forgotten
        // coordinate in a canvas paints one element at the wrong scale while everything around it is right.
        //
        // The un-transformed members of m_layoutRect are still read where only an extent is needed, because a
        // positive zoom scales them identically and reading the surface rect for them would suggest a difference
        // that is not there.
        const NLS::Maths::Rect surfaceRect = context.ToSurface(m_layoutRect);
        const auto styleTransform = MakeElementTransform(CurrentStyle(), surfaceRect);
        const auto localTransform = m_transform.IsIdentity() ? styleTransform : UITransform2D::Combine(m_transform, styleTransform);
        const NLS::UI::UITransform2D cumulativeTransform =
            NLS::UI::UITransform2D::Combine(context.GetInheritedTransform(), localTransform);

        // A cached subtree replaces this element and everything below it. It is only valid outside a mask (the
        // inherited stack would need re-interning) and when the element itself is not time-based; hosts enabling the
        // cache are responsible for keeping time-based controls out of the subtree.
        if (m_subtreePaintCacheEnabled &&
            context.GetMaskStackIndex() == NLS::UI::UIMaskStackNone &&
            !HasTimeBasedPaint())
        {
            UIPaintBlockKey subtreeKey = BuildPaintBlockKey(context, surfaceRect, cumulativeTransform);
            subtreeKey.paintVersion = m_subtreePaintVersion;
            if (m_hasSubtreeBlock && m_subtreeBlock != nullptr && m_subtreeBlockKey == subtreeKey)
            {
                AppendSubtreeBlock(snapshot);
                return;
            }
        }

        ++snapshot.diagnostics.nodeCount;
        ++snapshot.diagnostics.visibleNodeCount;

        NLS::UI::UIClipRect clip;
        // Scrolling clips its content by definition.
        //
        // A scroll container exists to show part of a larger surface, so content outside its rect must not
        // paint. Clipping only when clipChildren was set would let a scrolled row draw over the panel beside
        // it, which reads as a layout bug rather than as a missing flag -- and a host that scrolls would have
        // to remember both settings to get one behaviour.
        const bool hasLocalClip =
            ClipsChildren();
        const auto* inheritedClip = context.GetInheritedClip();
        if (hasLocalClip)
        {
            clip = RectToClip(GetChildClipRect(surfaceRect));
            if (inheritedClip)
                clip = IntersectClip(*inheritedClip, clip);
        }
        else if (inheritedClip)
        {
            clip = *inheritedClip;
        }
        // Captured before the element adds its own clip: that clip is part of the block and is remapped when the block
        // is reused in a snapshot whose clip table has different indices.
        const size_t firstPaintClip = snapshot.clips.size();
        const auto clipIndex = (hasLocalClip || inheritedClip)
            ? snapshot.AddClip(clip)
            : NLS::UI::UIClipIndexNone;

        // Told to the context before the control's paint hook runs, so a control that draws its own content can stay
        // inside the clip its element established. Without this the hook had no way to know the index and passed
        // UIClipIndexNone to every draw call, which put a widget in a scrolling list outside the list's clip.
        context.SetClipIndex(clipIndex);

        const size_t firstPaintBatch = snapshot.batches.size();
        const size_t firstPaintVertex = snapshot.vertices.size();
        const size_t firstPaintIndex = snapshot.indices.size();
        const size_t firstPaintTextRun = snapshot.textRuns.size();
        context.SetInheritedTransform(cumulativeTransform);

        // Own-paint blocks are cached for elements whose paint is not wall-clock dependent (a focused text field's
        // caret). Inside a mask the inherited stack is re-interned on reuse, so masked content caches too.
        const UIPaintBlockKey paintKey = BuildPaintBlockKey(context, surfaceRect, cumulativeTransform);
        const bool ownPaintCacheable = !HasTimeBasedPaint();
        const bool reusedOwnPaint = ownPaintCacheable && CanReuseOwnPaint(paintKey);
        if (reusedOwnPaint)
            AppendOwnPaintBlock(snapshot);

        if (!reusedOwnPaint)
        {
            const auto color = CurrentStyle().backgroundColor;
            const auto alpha = std::clamp(color.a * CurrentStyle().opacity, 0.0f, 1.0f);
            // A Mask with showMaskGraphic disabled still defines the stencil shape; it just does not paint the shared
            // background block. Every other element keeps this true.
            const bool paintsBackground = PaintsBackground();
            // A texture is drawn by the Image that owns it. This path drew it once by type tag, and an element
            // created through the factory is an Image whose OnPaint already covers the quad, the UV sub-rect and the
            // nine-slice -- so keeping this would draw every icon twice. What stays is the background fill, which is
            // the shared part every element paints.
            if (paintsBackground && surfaceRect.width > 0.0f && surfaceRect.height > 0.0f)
            {
                const auto& shadow = CurrentStyle().boxShadow;
                if (shadow.color.a > 0.0f && CurrentStyle().boxShadowScale > 0.0f)
                {
                    // An element clips its contents, while only its ancestors clip the outer shadow.
                    auto shadowContext = context;
                    shadowContext.SetClipIndex(inheritedClip ? snapshot.AddClip(*inheritedClip) : UIClipIndexNone);
                    const float zoom = context.GetTransform() ? context.GetTransform()->zoom : 1.0f;
                    const float scale = zoom * CurrentStyle().boxShadowScale;
                    const float blur = (std::max)(0.0f, shadow.blur);
                    const float opacity = std::clamp(shadow.color.a * CurrentStyle().opacity * context.GetInheritedOpacity(), 0.0f, 1.0f);
                    const int layers = blur > 0.0f ? 5 : 1;
                    float accumulated = 0.0f;
                    for (int i = layers - 1; i >= 0; --i)
                    {
                        const float t = layers == 1 ? 0.0f : static_cast<float>(i) / (layers - 1);
                        const float expand = (shadow.spread + blur * (2.0f * t - 1.0f)) * scale;
                        const NLS::Maths::Rect bounds{surfaceRect.x + shadow.offset.x * scale - expand,
                                                      surfaceRect.y + shadow.offset.y * scale - expand,
                                                      surfaceRect.width + 2.0f * expand,
                                                      surfaceRect.height + 2.0f * expand};
                        if (bounds.width <= 0.0f || bounds.height <= 0.0f)
                            continue;
                        auto tint = shadow.color;
                        // Weight the outer samples less and keep their combined opacity equal to the authored value.
                        const float weight = layers == 1 ? 1.0f : (1.0f - 0.8f * t) / 3.0f;
                        tint.a = std::clamp(opacity * weight / (1.0f - accumulated), 0.0f, 1.0f);
                        accumulated += opacity * weight;
                        PaintShadowLayer(shadowContext, bounds, tint);
                    }
                }
                if (alpha > 0.0f)
                {
                    NLS::Maths::Vector4 radii = CurrentStyle().cornerRadii;
                    if (radii.x <= 0.0f && radii.y <= 0.0f && radii.z <= 0.0f && radii.w <= 0.0f)
                        radii = { CurrentStyle().cornerRadius, CurrentStyle().cornerRadius, CurrentStyle().cornerRadius, CurrentStyle().cornerRadius };
                    AddStyleBackground(snapshot, surfaceRect, radii,
                        { color.r, color.g, color.b, alpha }, clipIndex,
                        static_cast<uint64_t>(context.GetDepth()));
                }

                if (CurrentStyle().backgroundImageTextureId != 0u && surfaceRect.width > 0.0f &&
                    surfaceRect.height > 0.0f)
                {
                    const float tintAlpha = std::clamp(
                        CurrentStyle().backgroundImageTint.a * CurrentStyle().opacity, 0.0f, 1.0f);
                    if (tintAlpha > 0.0f)
                    {
                        const bool hasSlice = (CurrentStyle().sliceInsets.x > 0.0f || CurrentStyle().sliceInsets.z > 0.0f ||
                            CurrentStyle().sliceInsets.y > 0.0f || CurrentStyle().sliceInsets.w > 0.0f) &&
                            CurrentStyle().backgroundImageWidth > 0.0f && CurrentStyle().backgroundImageHeight > 0.0f;
                        if (hasSlice)
                        {
                            const float leftSize = (std::min)(CurrentStyle().sliceInsets.x, surfaceRect.width * 0.5f);
                            const float rightSize = (std::min)(CurrentStyle().sliceInsets.z, surfaceRect.width * 0.5f);
                            const float bottomSize = (std::min)(CurrentStyle().sliceInsets.y, surfaceRect.height * 0.5f);
                            const float topSize = (std::min)(CurrentStyle().sliceInsets.w, surfaceRect.height * 0.5f);
                            const float u0 = CurrentStyle().backgroundImageUv.x;
                            const float v0 = CurrentStyle().backgroundImageUv.y;
                            const float u1 = CurrentStyle().backgroundImageUv.z;
                            const float v1 = CurrentStyle().backgroundImageUv.w;
                            const float uLeft = u0 + (u1 - u0) * (leftSize / CurrentStyle().backgroundImageWidth);
                            const float uRight = u1 - (u1 - u0) * (rightSize / CurrentStyle().backgroundImageWidth);
                            const float vTop = v0 + (v1 - v0) * (topSize / CurrentStyle().backgroundImageHeight);
                            const float vBottom = v1 - (v1 - v0) * (bottomSize / CurrentStyle().backgroundImageHeight);
                            const float xLeft = surfaceRect.x;
                            const float xRight = surfaceRect.x + surfaceRect.width;
                            const float xMiddle0 = xLeft + leftSize;
                            const float xMiddle1 = xRight - rightSize;
                            const float yTop = surfaceRect.y;
                            const float yBottom = surfaceRect.y + surfaceRect.height;
                            const float yMiddle0 = yTop + topSize;
                            const float yMiddle1 = yBottom - bottomSize;
                            const std::array<float, 4> tint { CurrentStyle().backgroundImageTint.r,
                                CurrentStyle().backgroundImageTint.g, CurrentStyle().backgroundImageTint.b, tintAlpha };
                            const auto drawSlice = [&](float x0, float y0, float x1, float y1,
                                float uv0, float vv0, float uv1, float vv1)
                            {
                                if (x1 <= x0 || y1 <= y0)
                                    return;
                                snapshot.AddTexturedQuad(x0, y0, x1, y1, { uv0, vv0 }, { uv1, vv1 },
                                    tint, clipIndex, CurrentStyle().backgroundImageTextureId,
                                    static_cast<uint64_t>(context.GetDepth()),
                                    CurrentStyle().backgroundImageGeneration);
                            };
                            drawSlice(xLeft, yTop, xMiddle0, yMiddle0, u0, v0, uLeft, vTop);
                            drawSlice(xMiddle0, yTop, xMiddle1, yMiddle0, uLeft, v0, uRight, vTop);
                            drawSlice(xMiddle1, yTop, xRight, yMiddle0, uRight, v0, u1, vTop);
                            drawSlice(xLeft, yMiddle0, xMiddle0, yMiddle1, u0, vTop, uLeft, vBottom);
                            drawSlice(xMiddle0, yMiddle0, xMiddle1, yMiddle1, uLeft, vTop, uRight, vBottom);
                            drawSlice(xMiddle1, yMiddle0, xRight, yMiddle1, uRight, vTop, u1, vBottom);
                            drawSlice(xLeft, yMiddle1, xMiddle0, yBottom, u0, vBottom, uLeft, v1);
                            drawSlice(xMiddle0, yMiddle1, xMiddle1, yBottom, uLeft, vBottom, uRight, v1);
                            drawSlice(xMiddle1, yMiddle1, xRight, yBottom, uRight, vBottom, u1, v1);
                        }
                        else
                        {
                            float tileWidth = CurrentStyle().backgroundSize.x > 0.0f
                                ? CurrentStyle().backgroundSize.x : surfaceRect.width;
                            float tileHeight = CurrentStyle().backgroundSize.y > 0.0f
                                ? CurrentStyle().backgroundSize.y : surfaceRect.height;
                            if (CurrentStyle().backgroundSizeMode != UIBackgroundSizeMode::Auto &&
                                CurrentStyle().backgroundImageWidth > 0.0f && CurrentStyle().backgroundImageHeight > 0.0f)
                            {
                                const float containScale = (std::min)(
                                    surfaceRect.width / CurrentStyle().backgroundImageWidth,
                                    surfaceRect.height / CurrentStyle().backgroundImageHeight);
                                const float coverScale = (std::max)(
                                    surfaceRect.width / CurrentStyle().backgroundImageWidth,
                                    surfaceRect.height / CurrentStyle().backgroundImageHeight);
                                const float scale = CurrentStyle().backgroundSizeMode == UIBackgroundSizeMode::Contain
                                    ? containScale : coverScale;
                                tileWidth = CurrentStyle().backgroundImageWidth * scale;
                                tileHeight = CurrentStyle().backgroundImageHeight * scale;
                            }
                            const float startX = CurrentStyle().backgroundRepeatX
                                ? surfaceRect.x + std::fmod(CurrentStyle().backgroundPosition.x, tileWidth)
                                : surfaceRect.x + CurrentStyle().backgroundPosition.x;
                            const float startY = CurrentStyle().backgroundRepeatY
                                ? surfaceRect.y + std::fmod(CurrentStyle().backgroundPosition.y, tileHeight)
                                : surfaceRect.y + CurrentStyle().backgroundPosition.y;
                            const int columns = CurrentStyle().backgroundRepeatX
                                ? (std::min)(64, static_cast<int>(std::ceil(surfaceRect.width / tileWidth)) + 1) : 1;
                            const int rows = CurrentStyle().backgroundRepeatY
                                ? (std::min)(64, static_cast<int>(std::ceil(surfaceRect.height / tileHeight)) + 1) : 1;
                            for (int row = 0; row < rows; ++row)
                            {
                                for (int column = 0; column < columns; ++column)
                                {
                                    const float left = startX + static_cast<float>(column) * tileWidth;
                                    const float top = startY + static_cast<float>(row) * tileHeight;
                                    snapshot.AddTexturedQuad(left, top, left + tileWidth, top + tileHeight,
                                        { CurrentStyle().backgroundImageUv.x, CurrentStyle().backgroundImageUv.y },
                                        { CurrentStyle().backgroundImageUv.z, CurrentStyle().backgroundImageUv.w },
                                        { CurrentStyle().backgroundImageTint.r, CurrentStyle().backgroundImageTint.g,
                                            CurrentStyle().backgroundImageTint.b, tintAlpha },
                                        clipIndex, CurrentStyle().backgroundImageTextureId,
                                        static_cast<uint64_t>(context.GetDepth()),
                                        CurrentStyle().backgroundImageGeneration);
                                }
                            }
                        }
                    }
                }

                const auto sideWidth = [&](float value, bool specified)
                {
                    const float candidate = specified ? value : CurrentStyle().borderWidth;
                    return (std::min)(candidate, (std::min)(surfaceRect.width, surfaceRect.height) * 0.5f);
                };
                const float topWidth = sideWidth(CurrentStyle().borderTopWidth, CurrentStyle().borderTopWidthSpecified);
                const float bottomWidth = sideWidth(CurrentStyle().borderBottomWidth, CurrentStyle().borderBottomWidthSpecified);
                const float leftWidth = sideWidth(CurrentStyle().borderLeftWidth, CurrentStyle().borderLeftWidthSpecified);
                const float rightWidth = sideWidth(CurrentStyle().borderRightWidth, CurrentStyle().borderRightWidthSpecified);
                const auto edgeColor = [&](const NLS::Maths::Color& side, bool specified)
                {
                    const NLS::Maths::Color& color = specified ? side : CurrentStyle().borderColor;
                    return std::array<float, 4>{ color.r, color.g, color.b,
                        color.a * CurrentStyle().opacity };
                };
                const uint64_t depth = static_cast<uint64_t>(context.GetDepth());
                const auto topColor = edgeColor(CurrentStyle().borderTopColor, CurrentStyle().borderTopColorSpecified);
                const auto bottomColor = edgeColor(CurrentStyle().borderBottomColor, CurrentStyle().borderBottomColorSpecified);
                const auto leftColor = edgeColor(CurrentStyle().borderLeftColor, CurrentStyle().borderLeftColorSpecified);
                const auto rightColor = edgeColor(CurrentStyle().borderRightColor, CurrentStyle().borderRightColorSpecified);
                const bool uniformBorder = topWidth > 0.0f && topWidth == bottomWidth &&
                    topWidth == leftWidth && topWidth == rightWidth && topColor == bottomColor &&
                    topColor == leftColor && topColor == rightColor;
                NLS::Maths::Vector4 borderRadii = CurrentStyle().cornerRadii;
                if (borderRadii.x <= 0.0f && borderRadii.y <= 0.0f &&
                    borderRadii.z <= 0.0f && borderRadii.w <= 0.0f)
                {
                    borderRadii = { CurrentStyle().cornerRadius, CurrentStyle().cornerRadius,
                        CurrentStyle().cornerRadius, CurrentStyle().cornerRadius };
                }
                const bool hasRoundedCorner = borderRadii.x > 0.0f || borderRadii.y > 0.0f ||
                    borderRadii.z > 0.0f || borderRadii.w > 0.0f;
                if (uniformBorder && hasRoundedCorner)
                {
                    AddRoundedBorder(snapshot, surfaceRect, borderRadii, topWidth, topColor, clipIndex, depth);
                }
                else
                {
                    if (topWidth > 0.0f)
                        snapshot.AddQuad(surfaceRect.x, surfaceRect.y,
                            surfaceRect.x + surfaceRect.width, surfaceRect.y + topWidth,
                            topColor, clipIndex, 0u, depth);
                    if (bottomWidth > 0.0f)
                        snapshot.AddQuad(surfaceRect.x, surfaceRect.y + surfaceRect.height - bottomWidth,
                            surfaceRect.x + surfaceRect.width, surfaceRect.y + surfaceRect.height,
                            bottomColor, clipIndex, 0u, depth);
                    if (leftWidth > 0.0f)
                        snapshot.AddQuad(surfaceRect.x, surfaceRect.y,
                            surfaceRect.x + leftWidth, surfaceRect.y + surfaceRect.height,
                            leftColor, clipIndex, 0u, depth);
                    if (rightWidth > 0.0f)
                        snapshot.AddQuad(surfaceRect.x + surfaceRect.width - rightWidth, surfaceRect.y,
                            surfaceRect.x + surfaceRect.width, surfaceRect.y + surfaceRect.height,
                            rightColor, clipIndex, 0u, depth);
                }
            }

            // Anything the control draws on top of the background, and before its children.
            //
            // Placed here rather than at the top of this function because the ordering is the contract: background, then
            // the control's own content, then its children, then anything drawn by an ancestor that paints after them.
            // A control that drew before the background would be painted over by its own fill.
            //
            // The context already carries this element's clip through clipIndex on the snapshot side and its inherited
            // clip on the context side, so a control drqs inside the same rectangle everything else here uses. That is
            // why the hook takes the context rather than a bare snapshot: a control that needs the element's surface
            // rect or its inherited clip should not have to recompute either.
            OnPaint(context);

            if (m_focused && m_focusable && CurrentStyle().focusRingVisible &&
                surfaceRect.width > 2.0f && surfaceRect.height > 2.0f)
            {
                const auto focusColor = CurrentStyle().borderColor.a > 0.0f
                    ? CurrentStyle().borderColor
                    : NLS::Maths::Color{0.36f, 0.55f, 0.80f, 1.0f};
                const float ring = 1.0f;
                const uint64_t ringDepth = static_cast<uint64_t>(context.GetDepth()) + 2u;
                const std::array<float, 4> ringColour{focusColor.r, focusColor.g, focusColor.b,
                    focusColor.a * CurrentStyle().opacity};
                NLS::Maths::Vector4 focusRadii = CurrentStyle().cornerRadii;
                if (focusRadii.x <= 0.0f && focusRadii.y <= 0.0f &&
                    focusRadii.z <= 0.0f && focusRadii.w <= 0.0f)
                {
                    focusRadii = { CurrentStyle().cornerRadius, CurrentStyle().cornerRadius,
                        CurrentStyle().cornerRadius, CurrentStyle().cornerRadius };
                }
                AddRoundedBorder(snapshot, surfaceRect, focusRadii, ring, ringColour, clipIndex, ringDepth);
            }

            const bool needsTransform = !cumulativeTransform.IsIdentity();
            if (needsTransform)
            {
                for (size_t index = firstPaintVertex; index < snapshot.vertices.size(); ++index)
                {
                    auto& position = snapshot.vertices[index].position;
                    const NLS::Maths::Vector2 mapped = cumulativeTransform.Apply({ position[0], position[1] });
                    position[0] = mapped.x;
                    position[1] = mapped.y;
                }
            }

            // Stamp this element's own batches (background, control content and focus ring) before the children paint.
            // The retained renderer keys reuse on this value; a zero key means the batch has no stable identity and is
            // rebuilt every pass.
            const uint64_t elementRenderKey = GetRenderKey();
            if (elementRenderKey != 0u)
            {
                uint64_t ordinal = 0u;
                for (size_t batchIndex = firstPaintBatch; batchIndex < snapshot.batches.size(); ++batchIndex)
                    snapshot.batches[batchIndex].renderKey = MixUIRenderKey(elementRenderKey, ordinal++);
            }

            if (m_renderEffect.type != NLS::UI::UIRenderEffectType::None)
            {
                for (size_t batchIndex = firstPaintBatch; batchIndex < snapshot.batches.size(); ++batchIndex)
                    snapshot.batches[batchIndex].effect = m_renderEffect;
            }

            // Keep this element's own geometry for the next frame. The block excludes children, so a descendant change
            // does not invalidate it.
            if (ownPaintCacheable)
            {
                if (StoreOwnPaintBlock(snapshot, firstPaintBatch, firstPaintVertex, firstPaintIndex,
                        firstPaintClip, firstPaintTextRun, paintKey))
                {
                    ++snapshot.diagnostics.paintBlockRebuildCount;
                }
            }
        }

        // Children are painted only where they are revealed. A collapsed tree node keeps its children -- they are what
        // it would show if opened -- but does not paint them, which is the half of expansion the state alone did not do.
        if (AreChildrenRevealed())
        {
            // A mask control opens its scope here and closes it after the last child, so the recorded Push/Pop
            // brackets exactly the batches its subtree produces.
            const uint32_t paintScopeToken = OnPaintChildrenBegin(context, surfaceRect);
            // The clip this element added, if any, is what its children must stay inside. Passing the element's own
            // CurrentStyle().opacity lets the context multiply it down: a container at 50% has to composite its children at
            // 50% too, or a half-transparent panel shows opaque rows inside it.
            const auto* childClip = (hasLocalClip || inheritedClip) ? &clip : nullptr;
            NLS::Maths::Vector2 childOrigin{ m_layoutRect.x, m_layoutRect.y };
            if (m_layout.mode == UILayoutMode::Scroll)
            {
                childOrigin.x -= m_scrollOffset.x;
                childOrigin.y -= m_scrollOffset.y;
            }
            auto childContext = context.ForChild(childClip, CurrentStyle().opacity, true, nullptr, childOrigin);
            const auto paintOrder = ChildPaintOrder();

            uint32_t childBudget = context.GetParallelSplitBudget();
            bool paintedInParallel = false;
            if (childBudget > 0u)
            {
                std::vector<const UIElement*> orderedChildren;
                orderedChildren.reserve(m_children.size());
                if (paintOrder.empty())
                {
                    for (const auto& child : m_children)
                    {
                        if (child)
                            orderedChildren.push_back(child.get());
                    }
                }
                else
                {
                    for (const size_t index : paintOrder)
                    {
                        const auto& child = m_children[index];
                        if (child)
                            orderedChildren.push_back(child.get());
                    }
                }

                if (orderedChildren.size() >= 2u)
                {
                    uint32_t nodeEstimate = 0u;
                    for (const auto* child : orderedChildren)
                    {
                        nodeEstimate += CountPaintNodes(*child, kMinParallelPaintNodes - nodeEstimate);
                        if (nodeEstimate >= kMinParallelPaintNodes)
                            break;
                    }

                    if (nodeEstimate >= kMinParallelPaintNodes)
                    {
                        // One snapshot per child subtree. Each job walks its subtree with the parent's inherited
                        // clip, depth, opacity and transform, then the results are appended in paint order.
                        std::vector<UIDrawSnapshot> childSnapshots(orderedChildren.size());
                        UIParallelPaintJob job;
                        job.children = orderedChildren.data();
                        job.baseContext = childContext;
                        job.outputs = childSnapshots.data();

                        NLS::Base::JobParallelForScheduleOptions options;
                        options.batchSize = 1u;
                        options.debugName = "UI.PaintChildren";
                        auto handle = NLS::Base::ScheduleParallelFor(job,
                            static_cast<uint32_t>(orderedChildren.size()), options);
                        if (handle.id != 0u)
                        {
                            NLS::Base::Complete(handle);
                            snapshot.diagnostics.parallelPaintJobCount +=
                                static_cast<uint32_t>(orderedChildren.size());
                            for (auto& childSnapshot : childSnapshots)
                                MergeDrawSnapshots(snapshot, std::move(childSnapshot));
                            paintedInParallel = true;
                        }
                    }
                    else
                    {
                        // The whole subtree is below the threshold, and every descendant is smaller still: the rest
                        // of the walk stays serial instead of re-counting at each level.
                        childBudget = 0u;
                    }
                }
            }

            if (!paintedInParallel)
            {
                childContext.SetParallelSplitBudget(childBudget);
                if (paintOrder.empty())
                {
                    for (const auto& child : m_children)
                    {
                        if (child)
                            child->BuildDrawSnapshotInternal(childContext);
                    }
                }
                else
                {
                    for (const size_t index : paintOrder)
                    {
                        const auto& child = m_children[index];
                        if (child)
                            child->BuildDrawSnapshotInternal(childContext);
                    }
                }
            }

            OnPaintChildrenEnd(context, surfaceRect, paintScopeToken);
        }

        if (m_subtreePaintCacheEnabled &&
            context.GetMaskStackIndex() == NLS::UI::UIMaskStackNone &&
            !HasTimeBasedPaint())
        {
            UIPaintBlockKey subtreeKey = BuildPaintBlockKey(context, surfaceRect, cumulativeTransform);
            subtreeKey.paintVersion = m_subtreePaintVersion;
            if (StoreSubtreeBlock(snapshot, firstSubtreeBatch, firstSubtreeVertex, firstSubtreeIndex,
                    firstSubtreeClip, firstSubtreeTextRun, firstSubtreeMaskLayer, firstSubtreeMaskStack,
                    initialNodeCount, initialVisibleNodeCount, initialParallelJobCount, subtreeKey))
            {
                ++snapshot.diagnostics.subtreeBlockRebuildCount;
            }
        }
    }

    void UIElement::MarkLayoutDirty()
    {
        // A layout change moves this element or something below it, so any cached subtree containing it is stale.
        // The transition is enough: while the flag stays set, every later change lands in the same rebuild.
        if (m_layoutDirty)
            return;
        m_layoutDirty = true;
        ++m_subtreePaintVersion;
        if (m_parent)
            m_parent->MarkLayoutDirty();
    }

    void UIElement::MarkPaintDirty()
    {
        // Own geometry is stale; ancestors only record that a descendant is dirty, so their own cached blocks stay
        // valid. The whole-frame cache still sees the root's subtree flag.
        ++m_paintVersion;
        ++m_subtreePaintVersion;
        m_paintDirty = true;
        m_subtreePaintDirty = true;
        for (UIElement* ancestor = m_parent; ancestor != nullptr; ancestor = ancestor->m_parent)
        {
            ++ancestor->m_subtreePaintVersion;
            ancestor->m_subtreePaintDirty = true;
        }
    }

    void UIElement::MarkPaintDirtyForElement()
    {
        // Kept as a distinct entry point for callers that used to mean "this element only". With the subtree flag the
        // propagation is the same: ancestors are told a descendant changed, never that their own geometry did.
        MarkPaintDirty();
    }

    namespace
    {
        struct SubtreeCachePolicyInfo
        {
            uint32_t nodeCount = 0u;
            bool canPaintFromTime = false;
        };

        SubtreeCachePolicyInfo CollectSubtreeCachePolicyInfo(const UIElement& element,
            std::unordered_map<const UIElement*, SubtreeCachePolicyInfo>& info)
        {
            SubtreeCachePolicyInfo result;
            result.nodeCount = 1u;
            result.canPaintFromTime = element.CanPaintFromTime();
            for (const auto& child : element.GetChildren())
            {
                if (!child)
                    continue;
                const auto childInfo = CollectSubtreeCachePolicyInfo(*child, info);
                result.nodeCount += childInfo.nodeCount;
                result.canPaintFromTime = result.canPaintFromTime || childInfo.canPaintFromTime;
            }
            info[&element] = result;
            return result;
        }

        void ClearSubtreeCacheFlags(UIElement& element)
        {
            element.SetSubtreePaintCacheEnabled(false);
            for (const auto& child : element.GetChildren())
            {
                if (child)
                    ClearSubtreeCacheFlags(*child);
            }
        }

        bool TryEnableSubtreeCache(UIElement& element,
            const std::unordered_map<const UIElement*, SubtreeCachePolicyInfo>& info,
            const uint32_t minimumNodes)
        {
            const auto found = info.find(&element);
            if (found == info.end() || found->second.nodeCount < minimumNodes)
                return false;

            const bool branch = element.GetChildren().size() >= 2u;
            if (!found->second.canPaintFromTime && branch)
            {
                element.SetSubtreePaintCacheEnabled(true);
                return true;
            }

            // A single-child chain is the same geometry one level up, and a subtree containing a text field cannot be
            // cached safely; in both cases the interesting containers are below.
            bool enabled = false;
            for (const auto& child : element.GetChildren())
            {
                if (child)
                    enabled = TryEnableSubtreeCache(*child, info, minimumNodes) || enabled;
            }
            return enabled;
        }
    }

    void ConfigureAutomaticSubtreePaintCache(UIElement& root, const bool enabled)
    {
        ClearSubtreeCacheFlags(root);
        if (!enabled)
            return;

        std::unordered_map<const UIElement*, SubtreeCachePolicyInfo> info;
        info.reserve(64u);
        (void)CollectSubtreeCachePolicyInfo(root, info);

        constexpr uint32_t minimumNodes = 8u;
        for (const auto& child : root.GetChildren())
        {
            if (child)
                (void)TryEnableSubtreeCache(*child, info, minimumNodes);
        }
    }

} // namespace NLS::UI
