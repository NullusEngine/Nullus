#include "UI/Core/VisualPanel.h"
#include "UI/Text/UIFontAtlas.h"
#include "UI/Text/UIFontTextShaper.h"
#include "UI/Layout/YogaLayoutEngine.h"

namespace NLS::UI
{
    // Defined here so the engine's definition stays out of the header. The holder exists only to give the
    // engine a stable address across a moved VisualPanel, which is why it is one member behind one pointer.
    struct VisualPanel::LayoutEngineHolder
    {
        YogaLayoutEngine engine;
    };

    VisualPanel::VisualPanel()
        : m_layoutEngine(std::make_unique<LayoutEngineHolder>())
    {
    }

    VisualPanel::~VisualPanel() = default;

    void VisualPanel::SetSettings(const PanelSettings& settings)
    {
        // A size or density change invalidates every layout rect the panel previously produced.
        // Recording that here is what makes a later frame refuse to reuse a snapshotted layout
        // computed against the old size.
        const bool sizeChanged = settings.width != m_settings.width ||
            settings.height != m_settings.height ||
            settings.dpiScale != m_settings.dpiScale;
        const bool cacheSettingChanged =
            settings.automaticSubtreeCache != m_settings.automaticSubtreeCache;
        m_settings = settings;
        if (sizeChanged)
        {
            m_lastStats = {};
            m_hasCachedSnapshot = false;
        }
        if (cacheSettingChanged)
            m_configuredSubtreeCacheRoot = nullptr;
    }

    void VisualPanel::SetRoot(std::unique_ptr<NLS::UI::UIElement> root, bool refreshDeclaredListeners)
    {
        SetFrameRoot(std::move(root), refreshDeclaredListeners);
        // Standalone hosts can measure the tree before the first paint.
        if (m_tree.GetRoot())
            m_layoutEngine->engine.Attach(*m_tree.GetRoot());
    }

    void VisualPanel::SetFrameRoot(std::unique_ptr<UIElement> root, bool refreshDeclaredListeners)
    {
        // A tree that already exists is reconciled against the new one rather than replaced. That is the
        // difference between a panel that rebuilds every row every frame and one that only touches what
        // changed: the rows keep their objects, so a scroll position, a caret or a selection on a row is
        // still there next frame instead of having to be carried across by hand.
        //
        // The first call has nothing to reconcile against, so it takes the root outright.
        if (m_tree.GetRoot() != nullptr && root)
        {
            m_tree.Reconcile(std::move(root), refreshDeclaredListeners);
        }
        else
        {
            m_tree.SetRoot(std::move(root));
        }

        // A new tree has never been laid out, so the next frame must arrange it even if the
        // surface size is unchanged.
        m_lastStats = {};
        m_hasCachedSnapshot = false;

        if (m_tree.GetRoot() != nullptr)
        {
            m_layoutEngine->engine.GetDirtyTracker().MarkAll();
            // A reconciled tree can reuse elements that were already resolved; the new structure still has to be
            // matched against the sheet (new ancestors, new sibling order, :root).
            m_tree.GetRoot()->MarkStyleDirty();
            ConfigureSubtreeCache();
        }
    }

    void VisualPanel::ConfigureSubtreeCache()
    {
        auto* root = m_tree.GetRoot();
        if (root == nullptr)
            return;
        if (root == m_configuredSubtreeCacheRoot &&
            m_settings.automaticSubtreeCache == m_configuredAutomaticSubtreeCache)
        {
            return;
        }
        ConfigureAutomaticSubtreePaintCache(*root, m_settings.automaticSubtreeCache);
        m_configuredSubtreeCacheRoot = root;
        m_configuredAutomaticSubtreeCache = m_settings.automaticSubtreeCache;
    }

    NLS::UI::UIElement* VisualPanel::GetRoot() const
    {
        return m_tree.GetRoot();
    }

    void VisualPanel::SetStyleSheet(
        std::shared_ptr<const NLS::UI::UIStyleSheet> styleSheet)
    {
        m_styleSheet = std::move(styleSheet);
        // A different sheet resolves different colours for the same tree, so the previous paint no
        // longer describes it.
        m_hasCachedSnapshot = false;
        if (m_tree.GetRoot() != nullptr)
        {
            m_tree.GetRoot()->MarkPaintDirty();
            m_tree.GetRoot()->MarkStyleDirty();
        }
    }

    void VisualPanel::ApplyStyle(const uint32_t stateMask)
    {
        if (!m_styleSheet || m_tree.GetRoot() == nullptr)
            return;
        // The sheet writes resolved per-element styles, so it runs after the tree exists and before
        // the snapshot is taken; running it between the two would leave one frame painted with the
        // previous rules.
        //
        // A clean tree resolves to the same styles it already holds, so the pass is skipped. An active transition
        // keeps it running because the target has to advance with wall-clock time. A non-zero state mask is a caller
        // imposing extra state, so it always resolves.
        if (stateMask == 0u && !m_tree.GetRoot()->IsStyleDirty() &&
            !m_tree.GetRoot()->HasActiveStyleTransition())
        {
            return;
        }
        m_styleSheet->ApplyTreeStyles(*m_tree.GetRoot(), stateMask, stateMask == 0u);
    }

    UIRenderTreeManager& VisualPanel::ResolveRenderTree() const
    {
        if (!m_renderTreeRequested)
        {
            if (m_hasCachedSnapshot)
            {
                m_renderTree.SetSnapshot(m_cachedSnapshot);
                m_renderTree.ProcessChanges();
            }
            m_renderTreeRequested = true;
        }
        return m_renderTree;
    }

    bool VisualPanel::BuildFrame(NLS::UI::UIDrawSnapshot& snapshot)
    {
        m_lastStats = {};
        m_lastDiagnostic.clear();

        // A panel with no extent cannot produce a meaningful snapshot: every layout rect would be
        // zero, and a renderer would draw a surface with nothing on it. Saying why is better than
        // handing back an empty frame that looks like a working UI that drew nothing.
        if (m_settings.width <= 0.0f || m_settings.height <= 0.0f)
        {
            m_lastDiagnostic = "VisualPanel has no extent: width=" +
                std::to_string(m_settings.width) + " height=" +
                std::to_string(m_settings.height);
            return false;
        }
        if (m_settings.dpiScale <= 0.0f)
        {
            m_lastDiagnostic = "VisualPanel has a non-positive dpi scale: " +
                std::to_string(m_settings.dpiScale);
            return false;
        }

        // The snapshot carries the surface in the units the renderer needs. The runtime's
        // producer already writes viewport and dpi into UIDrawSnapshot, so the panel does the
        // same rather than inventing a second hand-off type.
        snapshot.frameId = m_settings.frameId;
        snapshot.viewportWidth = static_cast<uint32_t>(m_settings.width);
        snapshot.viewportHeight = static_cast<uint32_t>(m_settings.height);
        snapshot.dpiScale = m_settings.dpiScale;

        // A panel with no tree still produces a valid surface: the renderer draws an empty one
        // rather than the caller having to special-case a host that has not attached a document
        // yet.
        if (m_tree.GetRoot() == nullptr)
        {
            m_lastStats.layoutPassCount = 0u;
            m_lastStats.nodeCount = 0u;
            m_lastStats.dirtyNodeCount = 0u;
            m_lastStats.drawBatchCount = static_cast<uint32_t>(snapshot.batches.size());
            m_lastStats.textRunCount = static_cast<uint32_t>(snapshot.textRuns.size());
            m_lastStats.snapshotReused = false;
            return true;
        }

        auto* root = m_tree.GetRoot();
        ConfigureSubtreeCache();
        const bool fontAtlasMatches =
            m_cachedFontAtlasTextureId == NLS::UI::GetUiFontAtlasTextureId() &&
            m_cachedFontAtlasTextureGeneration == NLS::UI::GetUiFontAtlasTextureGeneration() &&
            m_cachedFontAtlasContentGeneration ==
                NLS::UI::GetSharedUIFontAtlas().GetContentGeneration();
        const bool cacheMatches =
            m_hasCachedSnapshot &&
            m_cachedWidth == m_settings.width &&
            m_cachedHeight == m_settings.height &&
            m_cachedDpiScale == m_settings.dpiScale &&
            fontAtlasMatches &&
            !root->IsLayoutDirty() &&
            !root->IsPaintDirty() &&
            !root->IsStyleDirty() &&
            !root->HasActiveStyleTransition() &&
            !root->SubtreeHasTimeBasedPaint();
        if (cacheMatches)
        {
            // Nothing the frame depends on moved: reuse the previous geometry instead of re-resolving styles,
            // re-running layout and re-tessellating every element.
            snapshot = m_cachedSnapshot;
            snapshot.frameId = m_settings.frameId;
            snapshot.viewportWidth = static_cast<uint32_t>(m_settings.width);
            snapshot.viewportHeight = static_cast<uint32_t>(m_settings.height);
            snapshot.dpiScale = m_settings.dpiScale;
            m_lastStats.nodeCount = snapshot.diagnostics.nodeCount;
            m_lastStats.dirtyNodeCount = 0u;
            m_lastStats.drawBatchCount = static_cast<uint32_t>(snapshot.batches.size());
            m_lastStats.textRunCount = static_cast<uint32_t>(snapshot.textRuns.size());
            m_lastStats.snapshotReused = true;
            return true;
        }

        m_lastStats.dirtyNodeCount = root->CountDirtyNodes();
        const bool styleDirty = root->IsStyleDirty() || root->HasActiveStyleTransition();
        const bool layoutDirty = root->IsLayoutDirty();
        m_lastStats.stylePassCount = (styleDirty && m_styleSheet != nullptr) ? 1u : 0u;

        // Consume the dirty flags before the passes. A change made during style, layout or paint (a document
        // event adding a row, say) then marks the next frame instead of being cleared by this one.
        root->ClearDirtyFlags();

        // Style first, then layout: a rule can change padding or visibility, and arranging before
        // styling would lay the tree out against the previous frame's values.
        ApplyStyle(0u);
        root->ClearStyleDirtyFlags();

        // Arrange until the tree stops growing.
        //
        // A geometry callback may build content -- a virtualised grid that learns its viewport while being
        // arranged adds its rows -- and that content has never been arranged. Painting it unarranged leaves the
        // rows at zero size until some unrelated input forces another frame, which reads as a list that only
        // appears once the pointer moves over it. Each pass consumes the dirtiness it is about to satisfy, so the
        // check after arranging tells whether that pass produced more work; the count is bounded because a
        // callback can legitimately keep producing content and the frame still has to finish.
        constexpr uint32_t kMaxArrangePasses = 3u;
        const bool requiresLayout = layoutDirty || root->IsLayoutDirty() || m_layoutEngine->engine.GetDirtyTracker().IsWholeTreeDirty();
        if (!requiresLayout && root->IsPaintDirty())
            root->ClearDirtyFlags();
        for (uint32_t pass = 0u; requiresLayout && pass < kMaxArrangePasses; ++pass)
        {
            if (pass > 0u)
            {
                // Content added while arranging has never been matched against the sheet; its font size and
                // padding decide where it lands, so style it before the pass that arranges it.
                ApplyStyle(0u);
                root->ClearStyleDirtyFlags();
            }

            // A layout-dirty element means its Yoga inputs changed. Re-apply the authored layout records to
            // the Yoga nodes and force a full resolve; Calculate alone would keep the previous boxes. A style
            // pass can also change the resolved layout, so re-check after it ran.
            const bool mustAttach = pass > 0u || layoutDirty || root->IsLayoutDirty() || m_layoutEngine->engine.GetDirtyTracker().IsWholeTreeDirty();
            // The arrange below satisfies the dirtiness recorded so far. Clearing it first is what lets the
            // check after ApplyComputedLayout report only what the arrange itself created.
            root->ClearDirtyFlags();
            if (mustAttach)
            {
                m_layoutEngine->engine.GetDirtyTracker().MarkAll();
                m_layoutEngine->engine.Attach(*root);
            }

            // Layout is Yoga's. The panel attaches the tree and names the surface; the engine translates each
            // element's UILayoutParams into Yoga style, resolves the tree once, and writes the boxes back onto
            // the elements. No arithmetic happens here -- that is the point of having an engine at all.
            if (!m_layoutEngine->engine.Calculate(m_settings.width, m_settings.height, m_settings.dpiScale))
            {
                // A surface with no usable extent. A window reports a few pixels on the frame it opens, and
                // laying a tree out in that sliver paints something nobody can see.
                m_lastStats.layoutPassCount = 0u;
                m_lastStats.nodeCount = 0u;
                m_lastStats.dirtyNodeCount = 0u;
                m_lastStats.drawBatchCount = static_cast<uint32_t>(snapshot.batches.size());
                m_lastStats.textRunCount = static_cast<uint32_t>(snapshot.textRuns.size());
                m_lastStats.snapshotReused = false;
                return false;
            }
            root->ApplyComputedLayout();

            if (!root->IsLayoutDirty() || pass + 1u >= kMaxArrangePasses)
                break;
        }
        root->PropagateRenderData({}, { 0.0f, 0.0f, m_settings.width, m_settings.height });
        m_lastStats.layoutPassCount = requiresLayout ? 1u : 0u;

        root->BuildDrawSnapshot(snapshot);

        // Text runs stay in the snapshot for tooling, but the renderer consumes vertices, so the real
        // glyph quads are appended here -- the same call UIDocument makes at the same point in its own
        // build. Expanding text inside the element instead would be a second implementation of the
        // shaper, which is how a panel and a document end up disagreeing about a glyph's position.
        NLS::UI::AppendTextQuadGeometry(snapshot, m_settings.frameId);
        // Overlay-band geometry (an open dropdown list) has to end up past the tree that was painted after it. Shaping
        // first keeps the glyph batches in that same reorder, so a list's labels move with its rows.
        snapshot.FinalizePaintOrder();
        m_lastStats.paintPassCount = 1u;

        // Dock areas consume snapshots directly. Once exposed, the command tree can be held across frames.
        bool contentChanged = true;
        if (m_renderTreeRequested)
        {
            contentChanged = m_renderTree.SetSnapshot(snapshot);
            m_renderTree.ProcessChanges();
        }

        m_cachedSnapshot = snapshot;
        m_hasCachedSnapshot = true;
        m_cachedWidth = m_settings.width;
        m_cachedHeight = m_settings.height;
        m_cachedDpiScale = m_settings.dpiScale;
        m_cachedFontAtlasTextureId = NLS::UI::GetUiFontAtlasTextureId();
        m_cachedFontAtlasTextureGeneration = NLS::UI::GetUiFontAtlasTextureGeneration();
        m_cachedFontAtlasContentGeneration = NLS::UI::GetSharedUIFontAtlas().GetContentGeneration();

        m_lastStats.nodeCount = snapshot.diagnostics.nodeCount;
        m_lastStats.drawBatchCount = static_cast<uint32_t>(snapshot.batches.size());
        m_lastStats.textRunCount = static_cast<uint32_t>(snapshot.textRuns.size());
        // A frame that re-emitted identical geometry kept the previous command stream; report that rather than
        // claiming the renderer rebuilt it.
        m_lastStats.snapshotReused = !contentChanged;
        return true;
    }
}
