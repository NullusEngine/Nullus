#pragma once

#include "UI/UIDef.h"
#include "UI/Core/UIElement.h"
#include "UI/Styling/UIStyleSheet.h"
#include "UI/Core/VisualTree.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Rendering/UIRenderTreeManager.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace NLS::UI
{
    // The running context of one UI surface: it owns the layout and style passes for the tree
    // attached to it and produces a backend-neutral snapshot for the renderer.
    //
    // A panel is not a window and not a document. The editor host gives each editor window its
    // own panel, and the runtime host gives each UIDocument (or each panel settings asset) its
    // own panel. They share this type, and they share the snapshot the panel produces, which is
    // what lets one renderer serve both.
    //
    // The panel deliberately knows nothing about docking, inspector rows, undo, scene objects or
    // ImGui. Those belong to the hosts.
    struct PanelSettings
    {
        // Logical size the panel lays out against. The hosts set this from their own surface:
        // an editor window's content size, or a canvas reference resolution.
        float width = 0.0f;
        float height = 0.0f;
        // Physical pixels per logical unit, so a panel can be laid out once and drawn at either
        // a 1x or a 1.5x display without a second layout pass.
        float dpiScale = 1.0f;
        uint64_t frameId = 0u;
        // Chooses subtree paint-cache containers automatically. The policy skips text fields and single-child chains;
        // turn it off for a panel whose tree changes shape every frame faster than the policy can pay for itself.
        bool automaticSubtreeCache = true;
    };

    // What a panel reports after a frame, so a host can decide whether to block a frame or reuse
    // the last snapshot.
    struct PanelFrameStats
    {
        uint32_t layoutPassCount = 0u;
        // 1 when the style sheet resolved the tree this frame, 0 when the previous resolution was reused.
        uint32_t stylePassCount = 0u;
        // 1 when the tree produced a new draw snapshot, 0 when the cached snapshot was reused.
        uint32_t paintPassCount = 0u;
        uint32_t nodeCount = 0u;
        uint32_t dirtyNodeCount = 0u;
        uint32_t drawBatchCount = 0u;
        uint32_t textRunCount = 0u;
        bool snapshotReused = false;
    };

    class NLS_UI_API VisualPanel
    {
    public:
        VisualPanel();
        ~VisualPanel();

        VisualPanel(const VisualPanel&) = delete;
        VisualPanel& operator=(const VisualPanel&) = delete;

        // The surface's logical size and pixel density. Applying these marks the tree for a
        // relayout, because a panel whose size changed cannot reuse the previous layout rects.
        void SetSettings(const PanelSettings& settings);
        [[nodiscard]] const PanelSettings& GetSettings() const { return m_settings; }

        // Runs the per-frame work this panel owns and hands back the snapshot the renderer
        // consumes. This is the single entry point both hosts call, and it takes no ImGui state.
        //
        // Returns false when there is nothing to draw, in which case the caller may keep showing
        // the previous frame instead of presenting an empty surface.
        bool BuildFrame(NLS::UI::UIDrawSnapshot& snapshot);

        [[nodiscard]] const PanelFrameStats& GetLastFrameStats() const { return m_lastStats; }

        // Records why the last frame produced nothing, so a host can log a cause rather than
        // silently show a blank surface.
        [[nodiscard]] const std::string& GetLastDiagnostic() const { return m_lastDiagnostic; }

        /// @brief Materializes the current frame on first access and keeps the returned reference up to date.
        /// @return Commands owned by this panel.
        [[nodiscard]] UIRenderTreeManager& GetRenderTree() { return ResolveRenderTree(); }

        /// @brief Materializes the current frame for read-only command consumers.
        /// @return Commands owned by this panel.
        [[nodiscard]] const UIRenderTreeManager& GetRenderTree() const { return ResolveRenderTree(); }

        // The tree this panel drives. The panel holds a VisualTree, not a root pointer: the tree owns the root
        // and its identity registry, which is what makes a VisualElementHandle resolvable across frames.
        //
        // Passing a root is how a runtime host attaches a UIDocument's tree and how an editor host attaches an
        // editor surface's tree; both then call BuildFrame the same way.
        void SetRoot(std::unique_ptr<NLS::UI::UIElement> root, bool refreshDeclaredListeners = false);
        [[nodiscard]] NLS::UI::UIElement* GetRoot() const;
        // The tree itself, for a caller that needs handle resolution or an element count.
        [[nodiscard]] NLS::UI::VisualTree& GetTree() { return m_tree; }
        [[nodiscard]] const NLS::UI::VisualTree& GetTree() const { return m_tree; }

        // The style rules this panel applies to its tree.
        //
        // A panel that only holds per-element styles can do without one; a panel asked to look like a
        // product surface needs rules that select by type and state, which is what UIStyleSheet
        // expresses. Applying them here rather than in each host keeps one host from styling a tree
        // differently from another while both draw the same renderer.
        //
        // A null sheet clears styling; the tree keeps whatever per-element styles it was given.
        void SetStyleSheet(std::shared_ptr<const NLS::UI::UIStyleSheet> styleSheet);
        [[nodiscard]] const std::shared_ptr<const NLS::UI::UIStyleSheet>& GetStyleSheet() const
        {
            return m_styleSheet;
        }

        // Applies the current sheet to the tree without building a frame. Exposed so a host can style
        // a tree it is about to measure, and so a test can assert the resolved colours without
        // producing a snapshot.
        void ApplyStyle(uint32_t stateMask = 0u);

    private:
        friend class Panel;

        /**
         * @brief Installs a tree whose Yoga inputs will be attached after the next style pass.
         * @param root New content to reconcile with the current tree.
         * @param refreshDeclaredListeners Whether to replace listeners on retained controls.
         */
        void SetFrameRoot(std::unique_ptr<UIElement> root, bool refreshDeclaredListeners);

        // Runs the automatic subtree-cache policy when the root or the setting changed.
        void ConfigureSubtreeCache();
        PanelSettings m_settings;
        // The panel's one tree. Held by value rather than behind a pointer because the panel is the tree's
        // owner and lifetime: a tree that outlived its panel would be a tree nobody draws.
        NLS::UI::VisualTree m_tree;
        // Held, not owned: a host shares one sheet across the panels it styles.
        std::shared_ptr<const NLS::UI::UIStyleSheet> m_styleSheet;
        // The layout engine this panel drives. Yoga resolves the tree; the panel only tells it which tree and
        // which surface. One engine per panel keeps two surfaces from sharing a Yoga tree, which Yoga does not
        // allow -- a node belongs to exactly one tree.
        //
        // Held behind a pointer rather than by value: YogaLayoutEngine's definition includes Yoga's headers and
        // this header is reached by every consumer of the UI, including the renderer, which must not be given a
        // third-party layout engine's headers just because a panel holds one.
        struct LayoutEngineHolder;
        std::unique_ptr<LayoutEngineHolder> m_layoutEngine;
        PanelFrameStats m_lastStats;
        std::string m_lastDiagnostic;
        /// @brief Initializes the panel command stream from its most recent completed snapshot.
        /// @return Stable storage for callers that retain the stream between frames.
        UIRenderTreeManager& ResolveRenderTree() const;
        mutable UIRenderTreeManager m_renderTree;
        mutable bool m_renderTreeRequested = false;
        // Whole-frame cache. A clean tree with unchanged settings, style and font atlas reuses the previous snapshot
        // instead of re-resolving styles, re-running layout and re-tessellating every element.
        NLS::UI::UIDrawSnapshot m_cachedSnapshot;
        bool m_hasCachedSnapshot = false;
        float m_cachedWidth = 0.0f;
        float m_cachedHeight = 0.0f;
        float m_cachedDpiScale = 0.0f;
        uint64_t m_cachedFontAtlasTextureId = 0u;
        uint32_t m_cachedFontAtlasTextureGeneration = 0u;
        uint64_t m_cachedFontAtlasContentGeneration = 0u;
        // Automatic subtree-cache policy state. Reconfigured when the root or the setting changes.
        const UIElement* m_configuredSubtreeCacheRoot = nullptr;
        bool m_configuredAutomaticSubtreeCache = true;
    };
}
