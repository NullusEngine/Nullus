#pragma once

#include "UI/Layout/UICommon.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/UIDef.h"

#include <cstdint>

namespace NLS::UI
{
// How a snapshot build may use the shared job system.
//
// Auto lets a wide subtree paint its child subtrees concurrently when the job system is available; Serial keeps the
// walk on the calling thread, which is what a measurement or a determinism check asks for.
enum class UIPaintSchedule : uint8_t
{
    Auto,
    Serial
};

// The state a paint walk carries as it descends a tree.
//
// Everything a painted element needs from its ancestors used to be passed as separate arguments -- the
// inherited clip, the depth -- and every new piece of ancestor state added another parameter to every call.
// A context is the same information with somewhere to put the next one.
//
// What belongs here is only what an element inherits from above: the clip it must stay inside, how deep it
// is, and the opacity it is composited at. What does NOT belong here is anything an element decides for
// itself -- its own colour, its own rectangle -- because that is the element's, and a context that carried it
// would make the walk's state depend on which element happened to run last.
class NLS_UI_API UiPaintContext
{
public:
    UiPaintContext() = default;
    ~UiPaintContext() = default;

    // The surface being painted into. Held by reference: the context is the walk's state, not the snapshot's
    // owner, and a context that owned the snapshot could not be copied for a child.
    struct Surface
    {
        UIDrawSnapshot* snapshot = nullptr;
        // Whether the surface exists at all. A context with no snapshot still answers questions -- a caller
        // measuring what a tree WOULD paint uses one -- so the null is allowed and checked rather than
        // asserted away.
        [[nodiscard]] bool IsValid() const { return snapshot != nullptr; }
    };

    explicit UiPaintContext(UIDrawSnapshot& snapshot)
        : m_surface{ &snapshot }
    {
    }

    [[nodiscard]] UIDrawSnapshot& Snapshot() { return *m_surface.snapshot; }
    [[nodiscard]] const UIDrawSnapshot& Snapshot() const { return *m_surface.snapshot; }
    [[nodiscard]] bool IsValid() const { return m_surface.IsValid(); }

    // The same inherited state pointed at another snapshot. Parallel painting runs a child subtree into its own
    // snapshot; this is what gives that run the parent's clip, depth, opacity and transform without letting it write
    // into the parent's snapshot.
    [[nodiscard]] UiPaintContext WithSurface(UIDrawSnapshot& snapshot) const
    {
        UiPaintContext copy = *this;
        copy.m_surface.snapshot = &snapshot;
        return copy;
    }

    // How many subtree splits this walk may still start. Zero keeps the walk serial; a nonzero budget is consumed by
    // the first wide subtree that schedules its children, so a paint never nests job scheduling inside a job.
    [[nodiscard]] uint32_t GetParallelSplitBudget() const { return m_parallelSplitBudget; }
    void SetParallelSplitBudget(const uint32_t budget) { m_parallelSplitBudget = budget; }

    // The mask stack active below this element, or UIMaskStackNone. Batch/text recording stamps this value, so a
    // child's geometry carries the exact set of masks its ancestors opened.
    [[nodiscard]] uint32_t GetMaskStackIndex() const { return m_maskStackIndex; }

    // Opens a mask scope and interns the new combination in the snapshot. Mask controls call this from
    // OnPaintChildrenBegin and PopMaskLayer from OnPaintChildrenEnd. Deeper than MaxMaskDepth is ignored rather than
    // expanded: a chain that deep is outside what the stencil reference design targets.
    static constexpr uint32_t MaxMaskDepth = 8u;
    // Pushes a layer. Returns false when the nesting cap is reached and nothing was pushed; on success `stencilDepth`
    // is 1-based for Stencil layers and zero for Rect layers.
    bool PushMaskLayer(UIDrawSnapshot& snapshot, const UIDrawMaskLayer& layer, uint32_t& stencilDepth);
    void PopMaskLayer();
    [[nodiscard]] uint32_t GetStencilLayerCount() const { return m_stencilLayerCount; }

    // The clip an element must stay inside, already intersected with everything above it. Null means nothing
    // above clipped, which is the common case and worth distinguishing from "clipped to the whole surface":
    // an empty clip and no clip paint differently when a child adds its own.
    [[nodiscard]] const UIClipRect* GetInheritedClip() const
    {
        return m_hasInheritedClip ? &m_inheritedClip : nullptr;
    }

    // Depth from the root. Used for the sort key, so a child paints after its parent, and reported in the
    // snapshot's diagnostics.
    [[nodiscard]] uint32_t GetDepth() const { return m_depth; }

    [[nodiscard]] const UITransform2D& GetInheritedTransform() const { return m_inheritedTransform; }
    void SetInheritedTransform(const UITransform2D& transform) { m_inheritedTransform = transform; }

    // The clip the snapshot already holds for this element, so a control that draws its own content can stay inside
    // it without recomputing the intersection.
    //
    // Exposed because a control's OnPaint hook runs AFTER the base has added its clip to the snapshot, and a hook
    // that passed UIClipIndexNone to every draw call would paint outside the clip its own element established -- a
    // widget in a scrolling list would draw over the panel beside it, which reads as a layout bug rather than as a
    // missing parameter. The index is the base's answer; the hook only has to use it.
    //
    // UIClipIndexNone when this element and everything above it clips nothing, which is the common case.
    [[nodiscard]] uint32_t GetClipIndex() const { return m_clipIndex; }

    // Set by the base traversal for the duration of this element's paint, not by a control.
    void SetClipIndex(const uint32_t clipIndex) { m_clipIndex = clipIndex; }

    // The accumulated layout origin in effect for this element. ToSurface adds it to every rectangle, so a paint block
    // cached against one origin is not valid at another.
    [[nodiscard]] NLS::Maths::Vector2 GetLayoutOrigin() const { return m_layoutOrigin; }

    // The opacity this element is composited at: its own multiplied by every ancestor's. A tree that multiplied
    // only its own would let a container at 50% paint its children at 100%.
    [[nodiscard]] float GetInheritedOpacity() const { return m_inheritedOpacity; }

    // How canvas space under this element maps to the surface.
    //
    // A subtree that carries one -- a graph canvas, a zoomable diagram -- has its elements positioned in canvas
    // coordinates by ordinary layout, and this is the only place the mapping is applied. Null means no transform,
    // which is the case for every tree that is not a canvas and must not pay for one.
    //
    // Applied at paint time rather than at layout time on purpose. A canvas that wrote transformed coordinates back
    // into the elements would have to relayout its whole subtree on every pan and zoom, which for a graph of
    // thousands of nodes is exactly the work a view transform exists to avoid. Here a pan changes two numbers and
    // the next frame's walk reads them.
    struct Transform
    {
        // The canvas point drawn at the surface origin, and how many surface pixels one canvas unit occupies.
        NLS::Maths::Vector2 origin { 0.0f, 0.0f };
        float zoom = 1.0f;

        // A canvas point placed on the surface: scaled by the zoom, then offset by the origin. This is
        // CanvasView::CanvasToScreen's arithmetic, kept as a plain struct here because the paint path must not
        // depend on a layout type to describe a transform.
        [[nodiscard]] NLS::Maths::Vector2 Apply(const NLS::Maths::Vector2 canvas) const
        {
            return { (canvas.x - origin.x) * zoom, (canvas.y - origin.y) * zoom };
        }
    };

    // The transform in effect for this element, or null when there is none.
    [[nodiscard]] const Transform* GetTransform() const
    {
        return m_hasTransform ? &m_transform : nullptr;
    }

    // Establishes the transform for this walk. Called on the context of a canvas's root before it is painted; the
    // context is passed to the walk by reference, so this is what turns "the subtree below is in canvas
    // coordinates" into a fact every element in it can read.
    void SetActiveTransform(const Transform& transform)
    {
        m_transform = transform;
        m_hasTransform = true;
    }

    // Places a rectangle from this element's own space onto the surface.
    //
    // The one call every paint path uses instead of reading m_layoutRect directly. With no transform it returns the
    // rectangle unchanged -- a single branch, not a copy -- so a tree that is not a canvas costs what it did before.
    [[nodiscard]] NLS::Maths::Rect ToSurface(const NLS::Maths::Rect& rect) const;

    // Descends into a child. Returns a context the child is painted with; the parent's is unchanged, which is
    // what lets a parent paint itself after its children instead of having to save and restore.
    //
    // `childTransform` replaces the inherited transform when given. A canvas's root sets one; every descendant
    // receives it unchanged, because a nested canvas would otherwise compose two mappings that were each already
    // expressed in their own space and the second would be applied to coordinates the first had produced.
    [[nodiscard]] UiPaintContext ForChild(const UIClipRect* localClip, float ownOpacity, bool accumulates = true,
        const Transform* childTransform = nullptr, NLS::Maths::Vector2 parentOffset = {}) const;

private:
    Surface m_surface{};
    NLS::Maths::Vector2 m_layoutOrigin{};
    UIClipRect m_inheritedClip{};
    bool m_hasInheritedClip = false;
    uint32_t m_depth = 0u;
    // The clip this element added to the snapshot, which its own paint hook needs. Not inherited: a child computes
    // its own index from the intersection, so passing the parent's down would clip a child to its sibling's area.
    uint32_t m_clipIndex = UIClipIndexNone;
    float m_inheritedOpacity = 1.0f;
    Transform m_transform{};
    bool m_hasTransform = false;
    UITransform2D m_inheritedTransform {};
    uint32_t m_parallelSplitBudget = 0u;
    uint32_t m_maskLayerIndices[MaxMaskDepth] {};
    // The stack index to restore when each open layer is popped. Indexed by the open depth before the push.
    uint32_t m_maskStackHistory[MaxMaskDepth] {};
    uint32_t m_maskStencilHistory[MaxMaskDepth] {};
    uint32_t m_maskLayerCount = 0u;
    uint32_t m_stencilLayerCount = 0u;
    uint32_t m_maskStackIndex = UIMaskStackNone;
};
} // namespace NLS::UI
