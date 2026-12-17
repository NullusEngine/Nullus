#pragma once

#include "UI/UIDef.h"
#include "UI/Layout/UICommon.h"
#include "UI/Rendering/UIRenderEffect.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace NLS::UI
{
    // A batch/text run with this value does not use a clip rectangle.  Zero is
    // a valid clip index, so keeping a dedicated sentinel is required when
    // snapshots from multiple canvases are merged.
    inline constexpr uint32_t UIClipIndexNone = (std::numeric_limits<uint32_t>::max)();

    struct UIDrawVertex
    {
        float position[2] {};
        float uv[2] {};
        float color[4] { 1.0f, 1.0f, 1.0f, 1.0f };
        // 1.0 selects distance-field sampling for this vertex, 0.0 keeps coverage sampling.
        float sdf = 0.0f;
    };

    struct UIClipRect
    {
        float left = 0.0f;
        float top = 0.0f;
        float right = 0.0f;
        float bottom = 0.0f;
    };

    // A batch/text run with this value has no active mask stack.
    inline constexpr uint32_t UIMaskStackNone = (std::numeric_limits<uint32_t>::max)();

    // Sort keys at or above this band paint after the whole element tree.
    //
    // An open dropdown list has to cover the rows below its field, and those rows are siblings painted later in
    // document order. A key derived from tree depth cannot express that -- every later sibling outranks it -- so the
    // control raises its list into this band and FinalizePaintOrder moves the band to the end of the stream once the
    // tree and its text have been painted.
    inline constexpr uint64_t UIDrawOverlaySortKeyBand = uint64_t{1} << 58u;

    // How a recorded mask constrains the content inside it.
    //
    // Stencil is a shape written into the stencil buffer, so a later GPU pass can cut children to an arbitrary
    // element outline. Rect is the axis-aligned / rounded rectangle form that a shader can express with a signed
    // distance field and needs no stencil attachment.
    enum class UIMaskKind : uint8_t
    {
        Stencil = 0,
        Rect = 1
    };

    // One mask shape. Layers are shared by stacks: a nested mask reuses the outer layer and adds one more.
    struct UIDrawMaskLayer
    {
        UIMaskKind kind = UIMaskKind::Stencil;
        // The shape in surface space, already transformed by the element's paint context.
        UIClipRect rect {};
        // Corner order matches UIStyle::cornerRadii: top-left, top-right, bottom-right, bottom-left.
        NLS::Maths::Vector4 cornerRadii {};
        // SDF edge softness in surface pixels. Zero is a hard edge. Stencil masks ignore it.
        float softness = 0.0f;
        // Inverts the test: content inside the shape is hidden instead of kept.
        bool inverted = false;
        // 1-based nesting depth among active Stencil layers; zero for Rect layers. The GPU stencil pass uses this as
        // the stencil reference, and a mask write increments the parent's value.
        uint32_t stencilDepth = 0u;
        // Image-alpha stencil masks: the texture whose alpha writes the stencil. Zero id keeps
        // the geometric (rounded-rect) stencil shape; non-zero switches the write to sampled
        // texel alpha and the renderer discards texels below half alpha when writing.
        uint64_t textureId = 0u;
        uint32_t textureGeneration = 0u;
    };

    // The layers active for one draw. A batch stores an index into this list, not the stack itself, so nested masks
    // cost one small entry per unique combination instead of a vector in every batch. Copies derived from the same
    // push sequence compare equal and are interned.
    struct UIDrawMaskStack
    {
        std::vector<uint32_t> layerIndices;
    };

    struct UIDrawBatch
    {
        uint32_t firstVertex = 0u;
        uint32_t vertexCount = 0u;
        uint32_t firstIndex = 0u;
        uint32_t indexCount = 0u;
        uint32_t clipIndex = UIClipIndexNone;
        uint64_t textureId = 0u;
        uint64_t sortKey = 0u;
        uint32_t textureGeneration = 0u;
        UIRenderEffect effect {};
        // Stable identity used by the retained renderer to reuse this batch across frames. Zero means the batch has
        // no stable owner (a manually appended batch) and is rebuilt every pass.
        uint64_t renderKey = 0u;
        // Active mask stack at the time this batch was emitted, or UIMaskStackNone. The stack lives in the snapshot.
        uint32_t maskStackIndex = UIMaskStackNone;
        // Non-zero marks a stencil-mask-write draw: it writes the stencil buffer instead of colour. The value is the
        // stencil reference the mask's children test against.
        uint32_t stencilWriteRef = 0u;
        // Clears the stencil buffer to zero over this batch's geometry, writing no colour. Used once at the start of a
        // top-level Mask scope so sibling masks cannot inherit each other's references.
        bool stencilClear = false;
    };

    struct UIDrawSnapshotDiagnostics
    {
        uint32_t nodeCount = 0u;
        uint32_t visibleNodeCount = 0u;
        uint32_t batchCount = 0u;
        uint32_t clipCount = 0u;
        uint64_t uploadedVertexBytes = 0u;
        uint64_t uploadedIndexBytes = 0u;
        uint32_t textRunCount = 0u;
        // How many child subtrees this frame painted as job-system tasks. Zero means the whole walk stayed on the
        // calling thread.
        uint32_t parallelPaintJobCount = 0u;
        // Number of distinct mask layers and interned stacks this frame.
        uint32_t maskLayerCount = 0u;
        uint32_t maskStackCount = 0u;
        // Own-paint block cache activity: how many elements reused their cached background/content geometry and how
        // many had to rebuild it.
        uint32_t paintBlockHitCount = 0u;
        uint32_t paintBlockRebuildCount = 0u;
        // Subtree block cache activity for elements that opted in through SetSubtreePaintCacheEnabled.
        uint32_t subtreeBlockHitCount = 0u;
        uint32_t subtreeBlockRebuildCount = 0u;
        uint32_t subtreeBlockSkippedNodeCount = 0u;
    };

    struct UIDrawTextRun
    {
        std::string text;
        float x = 0.0f;
        float y = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
        float fontSize = 16.0f;
        std::array<float, 4> color { 1.0f, 1.0f, 1.0f, 1.0f };
        uint32_t clipIndex = 0u;
        uint64_t fontAssetId = 0u;
        uint64_t sortKey = 0u;
        uint16_t fontPixelSize = 16u;
        float letterSpacing = 0.0f;
        float paragraphSpacing = 0.0f;
        UIFontStyle fontStyle = UIFontStyle::Normal;
        float wordSpacing = 0.0f;
        bool noWrap = false;
        bool hasTransform = false;
        UITransform2D transform {};
        float outlineWidth = 0.0f;
        NLS::Maths::Color outlineColor { 0.0f, 0.0f, 0.0f, 1.0f };
        NLS::Maths::Vector2 shadowOffset { 1.0f, 1.0f };
        float shadowBlur = 0.0f;
        NLS::Maths::Color shadowColor { 0.0f, 0.0f, 0.0f, 0.0f };

        // How many batches the snapshot already held when this run was recorded.
        //
        // Text is not geometry until the shaper turns it into glyph quads, and the shaper runs after the tree has finished
        // producing its fills. This anchor is what lets the shaper weave those glyph batches back to the position the run
        // occupied: after every fill emitted before it and before every fill emitted after it. Without it a label painted
        // above everything, including fills produced later in the frame.
        //
        // The value is a build-time batch count, so the shaper inserts relative to it rather than treating it as a final
        // index; several runs can share one anchor and are expanded in their recorded order.
        uint32_t batchAnchor = 0u;
        // Colour boundaries inside `text`, as byte offsets into it.
        //
        // A run is laid out as one string so the shaper's wrapping and advances stay in charge of where each
        // character sits. Colouring a log line's timestamp apart from its message is then a matter of saying
        // where one colour ends, not of splitting the line into pieces and positioning them by hand -- which
        // would put the layout in a second place and lose the wrap.
        //
        // Empty means the whole run uses `color`. Otherwise each span is (byteOffset, colour), must start at 0
        // for the first entry, and applies from its offset until the next one's.
        std::vector<std::pair<size_t, std::array<float, 4>>> colorSpans;

        // Set when the producer already emitted glyph geometry for this run. The later shaper pass must skip it,
        // otherwise a label would be painted twice.
        bool geometryEmitted = false;

        // Stable identity of the element that owns this run, used to key the glyph batches the shaper produces.
        uint64_t renderKey = 0u;

        // Active mask stack when the run was recorded. Glyph batches inherit this from the run, so deferred text
        // stays inside the mask that owned it even though the quads are produced after the tree walk.
        uint32_t maskStackIndex = UIMaskStackNone;
    };

    // Render-thread input. The producer owns a complete snapshot for a frame;
    // consumers never observe the mutable UI tree.
    struct UIDrawSnapshot
    {
        uint64_t frameId = 0u;
        uint32_t viewportWidth = 0u;
        uint32_t viewportHeight = 0u;
        float dpiScale = 1.0f;
        std::vector<UIDrawVertex> vertices;
        std::vector<uint32_t> indices;
        std::vector<UIClipRect> clips;
        std::vector<UIDrawBatch> batches;
        std::vector<UIDrawTextRun> textRuns;
        std::vector<UIDrawMaskLayer> maskLayers;
        std::vector<UIDrawMaskStack> maskStacks;
        // The stack newly emitted batches and text runs are stamped with. Paint sets it from the context before
        // adding geometry; the shaper sets it from each text run before expanding glyph quads.
        uint32_t currentMaskStackIndex = UIMaskStackNone;
        UIDrawSnapshotDiagnostics diagnostics;

        void ResetGeometry()
        {
            vertices.clear();
            indices.clear();
            clips.clear();
            batches.clear();
            textRuns.clear();
            maskLayers.clear();
            maskStacks.clear();
            currentMaskStackIndex = UIMaskStackNone;
            diagnostics = {};
        }

        // Moves batches whose sort key is in UIDrawOverlaySortKeyBand past the element tree, keeping both groups in
        // their recorded order.
        //
        // The tree paints in document order and a batch's key is its depth, so a popup emitted by a control sits in
        // the middle of the stream: every sibling painted after the control would cover it. This is the one step that
        // turns the band a control writes into actual paint order, and it runs after text has been shaped so the
        // glyph batches that share the band move with the fills they belong to.
        //
        // The reorder stops at the first stencil write or clear. Those batches rewrite the stencil buffer for the
        // geometry that follows, so a batch moved past one would be tested against a reference written for a different
        // scope. Overlay geometry behind such a scope keeps its recorded order, which is the pre-existing behaviour.
        void FinalizePaintOrder()
        {
            const auto stencilScope = std::find_if(batches.begin(), batches.end(),
                [](const UIDrawBatch& batch) { return batch.stencilWriteRef != 0u || batch.stencilClear; });
            const bool hasOverlay = std::any_of(batches.begin(), stencilScope,
                [](const UIDrawBatch& batch) { return batch.sortKey >= UIDrawOverlaySortKeyBand; });
            if (!hasOverlay)
                return;

            // A stable partition, not a sort: both groups keep the order they were recorded in. A control that emits
            // several overlay batches (a list's border, fill, rows and text) already recorded them in paint order, and
            // keeping that order is what stops a re-sort from separating a list from its own rows.
            std::stable_partition(batches.begin(), stencilScope,
                [](const UIDrawBatch& batch) { return batch.sortKey < UIDrawOverlaySortKeyBand; });
        }

        uint32_t AddMaskLayer(const UIDrawMaskLayer& layer)
        {
            const auto index = static_cast<uint32_t>(maskLayers.size());
            maskLayers.push_back(layer);
            diagnostics.maskLayerCount = static_cast<uint32_t>(maskLayers.size());
            return index;
        }

        // Registers a stack and returns its index. Reusing an equal stack keeps the per-frame list proportional to the
        // number of distinct mask nesting combinations rather than to the number of batches.
        uint32_t InternMaskStack(const uint32_t* layerIndices, const uint32_t layerCount)
        {
            for (size_t stackIndex = 0u; stackIndex < maskStacks.size(); ++stackIndex)
            {
                const auto& stack = maskStacks[stackIndex];
                if (stack.layerIndices.size() != layerCount)
                    continue;
                bool equal = true;
                for (uint32_t index = 0u; index < layerCount; ++index)
                {
                    if (stack.layerIndices[index] != layerIndices[index])
                    {
                        equal = false;
                        break;
                    }
                }
                if (equal)
                    return static_cast<uint32_t>(stackIndex);
            }
            UIDrawMaskStack stack;
            stack.layerIndices.assign(layerIndices, layerIndices + layerCount);
            maskStacks.push_back(std::move(stack));
            diagnostics.maskStackCount = static_cast<uint32_t>(maskStacks.size());
            return static_cast<uint32_t>(maskStacks.size() - 1u);
        }

        // Records a text run with the current mask stack. Producers that build a run into a local vector before
        // appending it to the snapshot set maskStackIndex themselves.
        void AddTextRun(UIDrawTextRun run)
        {
            run.maskStackIndex = currentMaskStackIndex;
            textRuns.push_back(std::move(run));
            diagnostics.textRunCount = static_cast<uint32_t>(textRuns.size());
        }

        uint32_t AddClip(const UIClipRect& clip)
        {
            if (!clips.empty())
            {
                const auto& previous = clips.back();
                if (previous.left == clip.left && previous.top == clip.top &&
                    previous.right == clip.right && previous.bottom == clip.bottom)
                    return static_cast<uint32_t>(clips.size() - 1u);
            }
            clips.push_back(clip);
            diagnostics.clipCount = static_cast<uint32_t>(clips.size());
            return static_cast<uint32_t>(clips.size() - 1u);
        }

        void AddQuad(
            float left,
            float top,
            float right,
            float bottom,
            const std::array<float, 4>& color,
            uint32_t clipIndex = UIClipIndexNone,
            uint64_t textureId = 0u,
            uint64_t sortKey = 0u,
            uint32_t textureGeneration = 0u)
        {
            AddTexturedQuad(
                left,
                top,
                right,
                bottom,
                { 0.0f, 0.0f },
                { 1.0f, 1.0f },
                color,
                clipIndex,
                textureId,
                sortKey,
                textureGeneration);
        }

        // Textured variant. Glyphs supply atlas sub-rect UVs, so a plain 0..1
        // mapping is not enough.
        void AddTexturedQuad(
            float left,
            float top,
            float right,
            float bottom,
            const std::array<float, 2>& topLeftUv,
            const std::array<float, 2>& bottomRightUv,
            const std::array<float, 4>& color,
            uint32_t clipIndex = UIClipIndexNone,
            uint64_t textureId = 0u,
            uint64_t sortKey = 0u,
            uint32_t textureGeneration = 0u,
            float sdf = 0.0f)
        {
            const auto firstVertex = static_cast<uint32_t>(vertices.size());
            const auto firstIndex = static_cast<uint32_t>(indices.size());
            const UIDrawVertex quadVertices[] = {
                { { left, top }, { topLeftUv[0], topLeftUv[1] }, { color[0], color[1], color[2], color[3] }, sdf },
                { { right, top }, { bottomRightUv[0], topLeftUv[1] }, { color[0], color[1], color[2], color[3] }, sdf },
                { { right, bottom }, { bottomRightUv[0], bottomRightUv[1] }, { color[0], color[1], color[2], color[3] }, sdf },
                { { left, bottom }, { topLeftUv[0], bottomRightUv[1] }, { color[0], color[1], color[2], color[3] }, sdf }
            };
            vertices.insert(vertices.end(), std::begin(quadVertices), std::end(quadVertices));
            // Indices address vertices relative to this batch's base. Consumers
            // bind the batch base as the draw call's vertex offset, so baking
            // firstVertex into the indices as well shifted every quad by its own
            // offset: quad N sampled quad 2N, which made alternating glyphs
            // ("Score: 0" -> "Soe0") disappear.
            indices.insert(indices.end(), {
                0u, 1u, 2u,
                0u, 2u, 3u });
            batches.push_back({
                firstVertex, 4u, firstIndex, 6u, clipIndex, textureId,
                sortKey,
                textureId == 0u ? 0u : (textureGeneration == 0u ? 1u : textureGeneration) });
            batches.back().maskStackIndex = currentMaskStackIndex;
            diagnostics.batchCount = static_cast<uint32_t>(batches.size());
            diagnostics.uploadedVertexBytes =
                static_cast<uint64_t>(vertices.size() * sizeof(UIDrawVertex));
            diagnostics.uploadedIndexBytes =
                static_cast<uint64_t>(indices.size() * sizeof(uint32_t));
        }

        // A triangle, submitted as three vertices and one index triple.
        //
        // The snapshot is a triangle list: every existing primitive emits triangles, and the
        // consumer walks the indices rather than inspecting the shape. That is why a triangle costs
        // its own three vertices rather than a share of a shared quad -- there is no shape the
        // format rejects, only geometry a producer has to place.
        //
        // Untextured on purpose: a shape drawn from geometry has no atlas cell to sample. The
        // consumer substitutes the atlas's opaque white texel for a batch with no texture, so the
        // colour is what reaches the screen.
        void AddTriangle(
            const std::array<float, 2>& a,
            const std::array<float, 2>& b,
            const std::array<float, 2>& c,
            const std::array<float, 4>& color,
            uint32_t clipIndex = UIClipIndexNone,
            uint64_t sortKey = 0u)
        {
            AddTriangles({ a, b, c }, color, clipIndex, sortKey);
        }

        // A convex fan of triangles, submitted as one batch.
        //
        // The vertices are a strip of the shape's own points and the indices fan them: this is how
        // the curved primitives below are built, and it is exposed because a caller with a convex
        // polygon of its own -- an arrow head, a chevron -- should not have to decompose it by hand.
        //
        // The points must be given in one consistent winding and be convex around the fan origin
        // (the first point); a concave or self-crossing list fans into triangles that overlap
        // themselves, which draws as a shape with its own interior filled twice.
        void AddTriangleFan(
            const std::vector<std::array<float, 2>>& points,
            const std::array<float, 4>& color,
            uint32_t clipIndex = UIClipIndexNone,
            uint64_t sortKey = 0u)
        {
            if (points.size() < 3u)
                return;

            const auto firstVertex = static_cast<uint32_t>(vertices.size());
            const auto firstIndex = static_cast<uint32_t>(indices.size());
            const auto firstBatch = static_cast<uint32_t>(batches.size());

            for (const auto& point : points)
            {
                vertices.push_back({ { point[0], point[1] }, { 0.0f, 0.0f },
                    { color[0], color[1], color[2], color[3] } });
            }

            // Point i and i+1 against point 0. Two points produce nothing, so the loop starts at 2.
            for (size_t i = 2u; i < points.size(); ++i)
            {
                indices.push_back(0u);
                indices.push_back(static_cast<uint32_t>(i - 1u));
                indices.push_back(static_cast<uint32_t>(i));
            }

            batches.push_back({
                firstVertex,
                static_cast<uint32_t>(points.size()),
                firstIndex,
                static_cast<uint32_t>(indices.size() - firstIndex),
                clipIndex,
                0u,
                sortKey,
                0u });
            batches.back().maskStackIndex = currentMaskStackIndex;
            diagnostics.batchCount = static_cast<uint32_t>(batches.size());
            diagnostics.uploadedVertexBytes =
                static_cast<uint64_t>(vertices.size() * sizeof(UIDrawVertex));
            diagnostics.uploadedIndexBytes =
                static_cast<uint64_t>(indices.size() * sizeof(uint32_t));
            (void)firstBatch;
        }

        // A filled circle, built as a fan of `segments` triangles around its centre.
        //
        // Segments rather than a single ellipse because the format has no curved primitive. The
        // default trades a few dozen triangles for a circle that reads as round at the sizes a
        // status bar or a spinner uses; a caller drawing a large disc should raise it.
        //
        // A segment count below 3 produces nothing: two points are a line, not a disc.
        void AddFilledCircle(
            const std::array<float, 2>& center,
            const float radius,
            const std::array<float, 4>& color,
            const uint32_t segments = 24u,
            uint32_t clipIndex = UIClipIndexNone,
            uint64_t sortKey = 0u)
        {
            if (radius <= 0.0f || segments < 3u)
                return;

            const float step = 6.283185307179586f / static_cast<float>(segments);
            std::vector<std::array<float, 2>> points;
            points.reserve(segments);
            for (uint32_t index = 0u; index < segments; ++index)
            {
                const float angle = step * static_cast<float>(index);
                points.push_back({ center[0] + radius * std::cos(angle),
                    center[1] + radius * std::sin(angle) });
            }
            AddTriangleFan(points, color, clipIndex, sortKey);
        }

        // A dashed ring, built as one quad per dash.
        //
        // A ring has a hole, so it cannot be a fan: each dash is an annulus segment, which is two
        // triangles spanning the inner and outer radii. The dash count is what a caller animates --
        // rotating the start angle is how a spinner turns -- so it is a parameter rather than a
        // constant.
        void AddRing(
            const std::array<float, 2>& center,
            const float innerRadius,
            const float outerRadius,
            const float startAngle,
            const float sweepAngle,
            const std::array<float, 4>& color,
            const uint32_t segments = 24u,
            uint32_t clipIndex = UIClipIndexNone,
            uint64_t sortKey = 0u)
        {
            if (outerRadius <= 0.0f || innerRadius < 0.0f || innerRadius >= outerRadius ||
                segments < 2u || sweepAngle == 0.0f)
                return;

            const float step = sweepAngle / static_cast<float>(segments);
            const auto firstVertex = static_cast<uint32_t>(vertices.size());
            const auto firstIndex = static_cast<uint32_t>(indices.size());

            for (uint32_t index = 0u; index <= segments; ++index)
            {
                const float angle = startAngle + step * static_cast<float>(index);
                const float cosAngle = std::cos(angle);
                const float sinAngle = std::sin(angle);
                vertices.push_back({ { center[0] + innerRadius * cosAngle, center[1] + innerRadius * sinAngle },
                    { 0.0f, 0.0f },
                    { color[0], color[1], color[2], color[3] } });
                vertices.push_back({ { center[0] + outerRadius * cosAngle, center[1] + outerRadius * sinAngle },
                    { 0.0f, 0.0f },
                    { color[0], color[1], color[2], color[3] } });
            }

            // Each pair of consecutive segments contributes the quad between them, as two triangles.
            for (uint32_t index = 0u; index < segments; ++index)
            {
                const uint32_t inner = index * 2u;
                const uint32_t outer = inner + 1u;
                indices.insert(indices.end(), { inner, outer, inner + 2u, outer, outer + 2u, inner + 2u });
            }

            batches.push_back({
                firstVertex,
                static_cast<uint32_t>(vertices.size() - firstVertex),
                firstIndex,
                static_cast<uint32_t>(indices.size() - firstIndex),
                clipIndex,
                0u,
                sortKey,
                0u });
            batches.back().maskStackIndex = currentMaskStackIndex;
            diagnostics.batchCount = static_cast<uint32_t>(batches.size());
            diagnostics.uploadedVertexBytes =
                static_cast<uint64_t>(vertices.size() * sizeof(UIDrawVertex));
            diagnostics.uploadedIndexBytes =
                static_cast<uint64_t>(indices.size() * sizeof(uint32_t));
        }

    private:
        // The one place an untriangulated shape becomes vertices and indices.
        void AddTriangles(
            const std::vector<std::array<float, 2>>& points,
            const std::array<float, 4>& color,
            const uint32_t clipIndex,
            const uint64_t sortKey)
        {
            if (points.size() < 3u || points.size() % 3u != 0u)
                return;

            const auto firstVertex = static_cast<uint32_t>(vertices.size());
            const auto firstIndex = static_cast<uint32_t>(indices.size());
            for (const auto& point : points)
            {
                vertices.push_back({ { point[0], point[1] }, { 0.0f, 0.0f },
                    { color[0], color[1], color[2], color[3] } });
            }
            for (uint32_t index = 0u; index < static_cast<uint32_t>(points.size()); ++index)
                indices.push_back(index);

            batches.push_back({
                firstVertex,
                static_cast<uint32_t>(points.size()),
                firstIndex,
                static_cast<uint32_t>(points.size()),
                clipIndex,
                0u,
                sortKey,
                0u });
            batches.back().maskStackIndex = currentMaskStackIndex;
            diagnostics.batchCount = static_cast<uint32_t>(batches.size());
            diagnostics.uploadedVertexBytes =
                static_cast<uint64_t>(vertices.size() * sizeof(UIDrawVertex));
            diagnostics.uploadedIndexBytes =
                static_cast<uint64_t>(indices.size() * sizeof(uint32_t));
        }
    };

    // Bases returned when one snapshot's mask data is appended to another. The caller remaps the copied batches' and
    // text runs' maskStackIndex with RemapMaskStackIndex, because those indices are local to the source snapshot.
    struct UIMaskDataBases
    {
        uint32_t layerBase = 0u;
        uint32_t stackBase = 0u;
    };

    inline UIMaskDataBases AppendMaskData(UIDrawSnapshot& target, const UIDrawSnapshot& source)
    {
        UIMaskDataBases bases;
        bases.layerBase = static_cast<uint32_t>(target.maskLayers.size());
        bases.stackBase = static_cast<uint32_t>(target.maskStacks.size());
        if (source.maskLayers.empty() && source.maskStacks.empty())
            return bases;

        target.maskLayers.insert(target.maskLayers.end(), source.maskLayers.begin(), source.maskLayers.end());
        target.maskStacks.reserve(target.maskStacks.size() + source.maskStacks.size());
        for (const auto& sourceStack : source.maskStacks)
        {
            UIDrawMaskStack stack = sourceStack;
            for (auto& layerIndex : stack.layerIndices)
                layerIndex += bases.layerBase;
            target.maskStacks.push_back(std::move(stack));
        }
        target.diagnostics.maskLayerCount = static_cast<uint32_t>(target.maskLayers.size());
        target.diagnostics.maskStackCount = static_cast<uint32_t>(target.maskStacks.size());
        return bases;
    }

    inline uint32_t RemapMaskStackIndex(const uint32_t index, const uint32_t stackBase)
    {
        return index == UIMaskStackNone ? UIMaskStackNone : index + stackBase;
    }

    using UIDrawSnapshotPtr = std::shared_ptr<const UIDrawSnapshot>;

    // Small render hand-off used by the game and editor bridges. Backends can
    // consume Latest() from their render thread without touching the UI tree.
    class RHIUIRenderer
    {
    public:
        void Submit(std::shared_ptr<const UIDrawSnapshot> snapshot)
        {
            std::lock_guard lock(m_mutex);
            m_latest = std::move(snapshot);
        }

        [[nodiscard]] UIDrawSnapshotPtr Latest() const
        {
            std::lock_guard lock(m_mutex);
            return m_latest;
        }

        void Clear()
        {
            std::lock_guard lock(m_mutex);
            m_latest.reset();
        }

    private:
        mutable std::mutex m_mutex;
        UIDrawSnapshotPtr m_latest;
    };
}
