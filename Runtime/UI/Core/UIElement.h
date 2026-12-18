#pragma once

#include "UI/UIDef.h"
#include "UI/Rendering/UIRenderEffect.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Layout/UICommon.h"
#include "UI/Core/UIEvent.h"
#include "UI/Events/EventCallbackRegistry.h"
#include "UI/Events/EventDispatcher.h"
#include "UI/Rendering/UiPaintContext.h"

#include "Reflection/Macros.h"
#include "Core/UIElement.generated.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace NLS::UI
{
    class LayoutNode;
    class UIScheduler;
    struct UIStyleRule;
    // One child-subtree paint scheduled on the job system; defined in UIElement.cpp.
    struct UIParallelPaintJob;

    // A UI tree node, not an engine Object.
    //
    // It has no ObjectRecord, never enters the object graph, and has no
    // AwakeFromLoad lifecycle. Identity comes from the document's NLS::Guid
    // plus a runtime generation, so it does not need an InstanceID or the
    // process-wide registry lock every UI construction would take.
    //
    // ---- Open for inheritance ------------------------------------------------
    //
    // This used to be `final`, and every control subtype was a UIElementType enum value whose behaviour lived in
    // this class's switch statements. That had three consequences the type system could not fix:
    //
    //   A new control meant editing Measure, PerformDefaultAction, BuildDrawSnapshotInternal and HitTest, each of
    //   which is a place to forget one of the four.
    //
    //   A control's own data had nowhere to live except the shared payload blocks, so every element carried
    //   storage for dropdowns and shapes it would never use.
    //
    //   A C++ control could not be written outside this translation unit at all, because there was no way to
    //   express one.
    //
    // Now a control is a subclass with its own data and three overridable hooks: MeasureContent for its intrinsic
    // size, OnPaint for what it draws, and OnDefaultAction for what a click means to it. The traversal -- layout,
    // clip, opacity, child order, event capture/bubble -- stays here and in the managers, not in each subclass, so
    // a control cannot get the traversal subtly different from its neighbours.
    CLASS(NLS_UI_API UIElement)
    {
    public:
        // Registers UIElement itself, which is what makes its own state -- name, visibility, expansion -- reachable
        // from every control. A control's class carries the properties only IT has; the ones every element has belong
        // to the type every element is. Without this, a TreeNode could not reflect its expansion without keeping a
        // second copy of it, which is the double state this migration removes.
        GENERATED_BODY();
        using EventHandler = std::function<void(UIEvent&)>;

        UIElement(
            UIElementType type = UIElementType::Panel,
            std::string name = {},
            NLS::Guid nodeGuid = NLS::Guid::Empty());
        // Out of line rather than `= default`: the element owns a unique_ptr<LayoutNode> and LayoutNode is
        // only forward-declared here, so a defaulted destructor would need the complete type at every
        // instantiation point that destroys an element -- which is every caller that holds one.
        //
        // Virtual because a control is now a subclass: an element is owned through unique_ptr<UIElement> in every
        // tree in the framework, and a non-virtual destructor would run the base's and skip the control's, leaking
        // whatever the control allocated. This is the one place the "no virtual calls" rule does not apply -- the
        // destructor is not on a per-frame path, it runs once when an element dies.
        virtual ~UIElement();

        // UI elements are identity-bearing tree nodes owned through
        // unique_ptr. Copy and move stay deleted, matching the previous
        // Object base and preventing accidental tree duplication.
        UIElement(const UIElement&) = delete;
        UIElement& operator=(const UIElement&) = delete;
        UIElement(UIElement&&) = delete;
        UIElement& operator=(UIElement&&) = delete;

        [[nodiscard]] UIElementType GetElementType() const { return m_type; }
        [[nodiscard]] const std::string& GetName() const { return m_name; }
        void SetName(std::string name);
        [[nodiscard]] const std::string& GetBindingPath() const { return m_bindingPath; }
        void SetBindingPath(std::string bindingPath) { m_bindingPath = std::move(bindingPath); }
        [[nodiscard]] const std::string& GetClassName() const { return m_className; }
        void SetClassName(std::string className);
        void AddClass(std::string className);
        bool RemoveClass(std::string_view className);
        [[nodiscard]] bool HasClass(std::string_view className) const;
        void ClearClasses();
        [[nodiscard]] const std::vector<std::string>& GetClasses() const { return m_classes; }

        // Picking and focus model. `focusable` is seeded by SetInteractive and may be overridden explicitly.
        void SetPickingMode(UIPickingMode mode);
        [[nodiscard]] UIPickingMode GetPickingMode() const { return m_pickingMode; }
        void SetFocusable(bool focusable);
        [[nodiscard]] bool IsFocusable() const { return m_focusable; }

        /**
         * @brief Indicates whether the host or document explicitly set the focus policy.
         * @return True when navigation must honor the explicit focusable value.
         */
        [[nodiscard]] bool HasExplicitFocusPolicy() const
        {
            return m_focusableSpecified;
        }

        /**
         * @brief Controls sequential keyboard navigation without changing direct focus.
         * @param index Positive priorities precede zero. Negative values skip navigation.
         */
        void SetTabIndex(int32_t index)
        {
            m_tabIndex = index;
        }

        /**
         * @brief Installs a parsed inline NSS rule with precedence over sheet declarations.
         * @param rule Immutable rule or null to remove the inline declarations.
         */
        void SetInlineStyleRule(std::shared_ptr<const UIStyleRule> rule)
        {
            m_inlineStyleRule = std::move(rule);
            MarkStyleDirty();
        }

        /**
         * @brief Returns the inline declarations associated with this node.
         * @return The shared rule, empty for nodes without inline styles.
         */
        [[nodiscard]] const std::shared_ptr<const UIStyleRule>& GetInlineStyleRule() const
        {
            return m_inlineStyleRule;
        }

        /**
         * @brief Returns the sequential keyboard priority.
         * @return The assigned index, or zero for automatic tree order.
         */
        [[nodiscard]] int32_t GetTabIndex() const
        {
            return m_tabIndex;
        }
        void SetDelegatesFocus(bool delegates);
        [[nodiscard]] bool DelegatesFocus() const { return m_delegatesFocus; }

        void SetTooltip(std::string tooltip);
        [[nodiscard]] const std::string& GetTooltip() const { return m_tooltip; }

        void SetUsageHints(UIUsageHints hints);
        [[nodiscard]] UIScheduler& GetScheduler();
        [[nodiscard]] UIScheduler* GetSchedulerIfExists() const { return m_scheduler.get(); }

        void SetTransform(const UITransform2D& transform);
        [[nodiscard]] const UITransform2D& GetTransform() const { return m_transform; }

        // Computes this element and its children' render data. Called after layout by the panel/render-tree pass.
        void PropagateRenderData(const UITransform2D& parentTransform = {}, const NLS::Maths::Rect& parentClip = {});
        [[nodiscard]] const UIRenderData& GetRenderData() const { return m_renderData; }

        void SetAccessibilityRole(UIAccessibilityRole role);
        [[nodiscard]] UIAccessibilityRole GetAccessibilityRole() const { return m_accessibilityRole; }
        void SetAccessibilityLabel(std::string label);
        [[nodiscard]] const std::string& GetAccessibilityLabel() const { return m_accessibilityLabel; }
        void SetAccessibilityHint(std::string hint);
        [[nodiscard]] const std::string& GetAccessibilityHint() const { return m_accessibilityHint; }
        [[nodiscard]] UIUsageHints GetUsageHints() const { return m_usageHints; }
        [[nodiscard]] const NLS::Guid& GetNodeGuid() const { return m_nodeGuid; }
        [[nodiscard]] uint32_t GetGeneration() const { return m_generation; }
        // Stable identity used by the retained renderer to key the batches this element produces. Zero means the
        // element has no stable identity yet and its batches are rebuilt every pass.
        [[nodiscard]] uint64_t GetRenderKey() const;

        [[nodiscard]] UIElement* GetParent() const { return m_parent; }
        [[nodiscard]] bool ContainsElement(const UIElement* candidate) const;
        [[nodiscard]] const std::vector<std::unique_ptr<UIElement>>& GetChildren() const { return m_children; }
        UIElement& AddChild(std::unique_ptr<UIElement> child);
        /**
         * @brief Inserts a child without detaching existing siblings.
         * @param index Position in paint and input order, up to the current child count.
         * @param child Child whose ownership is transferred to this element.
         * @return The inserted element.
         */
        UIElement& InsertChild(size_t index, std::unique_ptr<UIElement> child);
        std::unique_ptr<UIElement> RemoveChild(UIElement& child);
        void ClearChildren();

        // Detaches every child and hands them to the caller, leaving this element with none.
        //
        // For a reconciler that is about to reassemble the child list: it has to own the elements while it
        // decides which are reused and which are dropped, and an element that is still in the old list cannot
        // be moved into the new one.
        [[nodiscard]] std::vector<std::unique_ptr<UIElement>> TakeChildren();

        // Replaces the child list wholesale, taking ownership.
        //
        // The children's parent pointers are set by this call, so a caller does not have to.
        void SetChildren(std::vector<std::unique_ptr<UIElement>> children);

        UIElement* FindByGuid(const NLS::Guid& guid);
        const UIElement* FindByGuid(const NLS::Guid& guid) const;
        UIElement* FindByName(const std::string& name);
        const UIElement* FindByName(const std::string& name) const;

        [[nodiscard]] const UILayoutParams& GetLayout() const { return m_layout; }
        void SetLayout(const UILayoutParams& layout);
        [[nodiscard]] const UIStyle& GetStyle() const { return CurrentStyle(); }
        // Effective visibility for this node. NSS display:none removes the node from layout and must also suppress
        // painting, focus, hit testing, and accessibility even though it does not change UIStyle::visible.
        [[nodiscard]] bool IsVisible() const
        {
            return CurrentStyle().visible && m_layout.display != UIDisplay::None;
        }
        [[nodiscard]] bool IsVisibleInHierarchy() const
        {
            for (const UIElement* ancestor = this; ancestor != nullptr; ancestor = ancestor->m_parent)
                if (!ancestor->IsVisible())
                    return false;
            return true;
        }
        void SetStyle(const UIStyle& style);
        // The style before rule resolution: what a caller set through SetStyle or the property setters. A style sheet
        // resolves its rules against this and writes only the resolved style, so removing a rule reverts to the
        // authored value instead of leaving the last resolved value behind.
        [[nodiscard]] const UIStyle& GetAuthoredStyle() const;
        [[nodiscard]] const UILayoutParams& GetAuthoredLayout() const { return m_authoredLayout; }
        // Resolved style entry point used by UIStyleSheet: starts or advances a
        // declarative transition towards `target` at the given monotonic time. It
        // must not write `target` back into the authored base.
        void ApplyStyleTarget(const UIStyle& target, double nowSeconds);
        // Applies a resolved value without touching the authored base.
        void SetResolvedStyle(const UIStyle& style);
        void SetResolvedLayout(const UILayoutParams& layout);
        [[nodiscard]] const NLS::Maths::Rect& GetLayoutRect() const { return m_layoutRect; }
        [[nodiscard]] NLS::Maths::Vector2 GetMeasuredSize() const { return m_measuredSize; }

        // Text-capable controls override these. Plain elements hold no text.
        virtual void SetText(std::string text);
        [[nodiscard]] virtual const std::string& GetText() const;

        // What a control's editing session currently holds, which is not the same thing as GetText.
        //
        // The distinction matters and used to be papered over by two objects each keeping a copy: GetText is the text
        // an element DRAWS -- a label's caption, a row's name -- and a TextField draws its committed value there too.
        // What the user has typed so far is the field's edit buffer, which is not committed yet and which no other
        // element has at all.
        //
        // Returns false when the element has no editing session, and a caller that gets false should treat that as an
        // error rather than as "the text is empty": an element with no edit session and one with an empty buffer are
        // different states, and a caller that conflated them would read a cleared field as a missing control.
        [[nodiscard]] bool TryGetEditableText(std::string& outValue) const
        {
            return TryGetEditableTextHook(outValue);
        }

        // The buffer as a string, empty when the element has no edit session. The convenience for a caller that only
        // wants to compare or display it.
        [[nodiscard]] std::string GetEditableText() const
        {
            std::string value;
            (void)TryGetEditableText(value);
            return value;
        }

        // A caller-defined identity carried by this element, zero when it has none.
        //
        // A host that rebuilds its tree every frame keeps per-element state -- which row is selected, which is
        // expanded -- and has to name the element again on the next frame. Text cannot do it: two rows can share a
        // label, a rename changes it, and the built label may carry decoration the caller never used. The element
        // is the only thing that spans both frames in a stable way, so the identity travels with it.
        //
        // The UI core never interprets this value; it only carries it.
        void SetIdentity(uint64_t identity) { m_identity = identity; }
        [[nodiscard]] uint64_t GetIdentity() const { return m_identity; }
        // Returns whether this element supports the requested scalar property.
        virtual bool SetValue(float value) { (void)value; return false; }
        [[nodiscard]] float GetValue() const;
        virtual bool SetChecked(bool checked);
        [[nodiscard]] bool IsChecked() const;
        void SetSelected(bool selected);
        [[nodiscard]] bool IsSelected() const { return m_selected; }

        // Whether a tree row is expanded to reveal its children.
        //
        // A collapsed node still owns its children -- they exist, they are merely not laid out or
        // painted -- because rebuilding a tree's children on every expand would discard their state.
        // Hiding them is a layout decision, not an ownership one.
        void SetExpanded(bool expanded);
        [[nodiscard]] bool IsExpanded() const { return m_expanded; }

        // Whether this element's children are part of the surface this frame.
        //
        // A tree node that is collapsed keeps its children but does not show them; every other kind of element shows
        // its children whenever it is visible itself. The distinction matters to the three places that walk children --
        // arrange, paint and hit test -- because all three have to agree: laying out a collapsed node's children would
        // put them where nothing draws them, and hit testing them would make a row that is not on screen clickable.
        //
        // The answer comes from ShouldRevealChildren, which a control can override. It is not a virtual call for
        // nothing: a tree row is not the only thing that hides its children, and the old implementation named the
        // TreeNode type directly, which meant a control that wanted the same behaviour had to become that type.
        [[nodiscard]] bool AreChildrenRevealed() const { return ShouldRevealChildren(); }
        void SetVisible(bool visible);
        void SetEnabled(bool enabled);
        void SetInteractive(bool interactive);
        void SetOpacity(float opacity);
        // Requests a composited effect for this element and its subtree. The paint
        // pass stamps it onto every batch produced while the element is current.
        void SetRenderEffect(const NLS::UI::UIRenderEffect& effect);
        [[nodiscard]] const NLS::UI::UIRenderEffect& GetRenderEffect() const { return m_renderEffect; }
        void SetColor(NLS::Maths::Color color);
        void SetBackgroundColor(NLS::Maths::Color color);
        // Rounds the shared background fill. A control that wants the old hub's 4-6 px button corners sets this
        // instead of painting its own geometry; hit testing remains rectangular.
        void SetCornerRadius(float radius);
        [[nodiscard]] float GetCornerRadius() const { return CurrentStyle().cornerRadius; }
        void SetInvalid(bool invalid);
        [[nodiscard]] bool IsInvalid() const { return m_invalid; }
        void SetHovered(bool hovered);
        void SetPressed(bool pressed);
        void SetFocused(bool focused);
        [[nodiscard]] bool IsHovered() const { return m_hovered; }
        [[nodiscard]] bool IsPressed() const { return m_pressed; }
        [[nodiscard]] bool IsFocused() const { return m_focused; }
        [[nodiscard]] uint32_t GetStateMask() const;

        // Whether the pointer is what moves the focus: a container that paints a background should not take focus
        // from the button beside it.
        //
        // Public because the router asks it of an element it does not own. Virtual because the answer is the
        // element's, not the tree's, and a subclass has to be able to say yes.
        [[nodiscard]] virtual bool ShouldTakeFocus() const;

        // Whether this element is the one that wants raw text input, as opposed to a command key.
        //
        // Asked by the keyboard router of the focused element, and it has to be the element's own answer: the router
        // used to test `GetElementType() == UIElementType::TextField`, which made typing a property of an enum value
        // rather than of the control -- and a C++ subclass could not receive typing at all. A button that returned
        // true would swallow every character; a field that returned false would never be typed into.
        //
        // The default is false: appending or inserting characters is not something a container does.
        [[nodiscard]] virtual bool AcceptsTextInput() const;

        // ---- Values a control owns ---------------------------------------------
        //
        // A control that used to store its value in a shared payload owns it itself now, so the element's public
        // readers have to ask the control rather than read a field nothing writes. These hooks are the bridge, and
        // they are virtual because the answer is the control's: a base element has no checked state, and a Toggle
        // does.
        //
        // Why the readers below are not simply deleted: they have callers outside the framework -- a Lua binding,
        // a document reconciler, a canvas component -- that reach an element it was handed without knowing which
        // class it is. Making them delegate keeps one API and one source of truth, where deleting them would push
        // a dynamic_cast into every one of those callers.
        //
        // A hook returns false when the control does not own that value, and the reader then answers with the base's
        // own storage. That is what makes an element created by tag keep working while the migration is part-way.

        [[nodiscard]] virtual bool TryGetCheckedValue(bool& outValue) const;
        [[nodiscard]] virtual bool TryGetNumberValue(float& outValue) const;
        [[nodiscard]] virtual bool TryGetEditableTextHook(std::string& outValue) const;

        void SetFont(uint64_t fontAssetId, uint16_t pixelSize = 16u);
        [[nodiscard]] uint64_t GetFontAssetId() const { return m_fontAssetId; }
        [[nodiscard]] uint16_t GetFontPixelSize() const { return m_fontPixelSize; }
        void SetScrollOffset(NLS::Maths::Vector2 offset);
        [[nodiscard]] NLS::Maths::Vector2 GetScrollOffset() const { return m_scrollOffset; }

        [[nodiscard]] bool IsLayoutDirty() const { return m_layoutDirty; }
        // True when this element or a descendant needs repainting. A control that only changes its own paint marks
        // this through MarkPaintDirtyForElement without pretending its ancestors' own geometry changed.
        [[nodiscard]] bool IsPaintDirty() const { return m_paintDirty || m_subtreePaintDirty; }
        // True when a selector, inherited property or authored style may resolve differently than last pass. Marked by
        // class/name/state/hierarchy/authored changes and cleared after a style pass.
        [[nodiscard]] bool IsStyleDirty() const { return m_styleDirty; }
        /// @brief Checks whether this element may change the cascade for all its children.
        /// @return True for a local change, false for changes confined to descendants.
        [[nodiscard]] bool IsLocalStyleDirty() const
        {
            return m_localStyleDirty;
        }
        void MarkStyleDirty();
        void ClearStyleDirtyFlags();
        // True while any element in this subtree is running a declarative style transition. A host must keep running
        // the style pass while this is true, or the transition freezes.
        [[nodiscard]] bool HasActiveStyleTransition() const;
        // True when any element paints from wall-clock time rather than stored state (a blinking text caret). A host
        // that caches whole frames must keep rebuilding while this is true.
        [[nodiscard]] bool SubtreeHasTimeBasedPaint() const;
        [[nodiscard]] virtual bool HasTimeBasedPaint() const { return false; }
        // True when this control can ever paint from wall-clock time, regardless of its current state. Used when
        // choosing subtree-cache containers: a text field is excluded even while it is not focused, because focus can
        // change later without a structural edit.
        [[nodiscard]] virtual bool CanPaintFromTime() const { return false; }
        [[nodiscard]] bool SubtreeCanPaintFromTime() const;
        // Number of nodes whose paint or layout is stale. Diagnostics for the host's frame stats.
        [[nodiscard]] uint32_t CountDirtyNodes() const;
        void ClearDirtyFlags();

        // Opt-in subtree geometry cache. When enabled, a clean subtree appends its cached snapshot and the walk does
        // not descend into it. The host must only enable this on containers whose subtree has no time-based paint
        // (a focused text caret), and outside a stencil mask; layout and paint changes anywhere below the element
        // invalidate the block.
        void SetSubtreePaintCacheEnabled(bool enabled);
        [[nodiscard]] bool IsSubtreePaintCacheEnabled() const { return m_subtreePaintCacheEnabled; }
        // Clears the flag on this element and every ancestor. A control that can paint from time calls this when it
        // enters the tree, so a container enabled earlier cannot freeze its caret.
        void DisableSubtreeCacheOnAncestors();
        // External resources (the font atlas, for example) can make cached paint
        // geometry stale, so hosts need to request a rebuild explicitly.
        void MarkPaintDirty();

        NLS::Maths::Vector2 Measure(NLS::Maths::Vector2 availableSize);
        UIElement* HitTest(NLS::Maths::Vector2 point);
        const UIElement* HitTest(NLS::Maths::Vector2 point) const;

    protected:
        // ---- Control extension hooks --------------------------------------------
        //
        // The three things a control decides for itself. Everything else -- how the tree is walked, what clip and
        // opacity a child inherits, how a bubble phase is ordered, when layout is dirty -- is the base's, so that
        // two controls cannot disagree about it.
        //
        // A subclass overrides only what it actually decides. The defaults below are a plain container's answers,
        // which is what makes a UIElement usable directly as a layout container: it measures its children and
        // paints a background, and that is a correct panel.

        // This element's own content size, given the space available to it.
        //
        // Called after the child measurement the base does for containers, and only when the layout does not
        // already fix a size. Returning zero in an axis means "that axis is decided by the children or by the
        // layout", which is why the default returns zero rather than guessing.
        //
        // The padding has already been subtracted from `available` and is added back by the caller, so a control
        // returns the size of its content and does not account for the element's own padding.
        [[nodiscard]] virtual NLS::Maths::Vector2 MeasureContent(NLS::Maths::Vector2 availableContentSize) const;

        // Paints this element's own visual content, not its children.
        //
        // The context already carries this element's resolved transform, its clip and its opacity, so a control
        // draws in its own local space and never applies any of the three itself. Children are painted by the
        // traversal after this returns, at the depth and clip this element set up.
        //
        // Const because painting must not change state: a control that mutated while drawing would make the
        // frame depend on how many times something was drawn.
        virtual void OnPaint(UiPaintContext& context) const;

        /**
         * @brief Paints one shadow sample behind this element using its silhouette.
         * @param context Surface and ancestor clip for the shadow.
         * @param bounds Offset and expanded surface bounds for this sample.
         * @param color Shadow color with sample weight and inherited opacity applied.
         */
        virtual void PaintShadowLayer(UiPaintContext & context, const NLS::Maths::Rect& bounds, const NLS::Maths::Color& color) const;

        // Whether the shared background, border and background-image block is drawn for this element. A stencil
        // Mask that does not show its mask graphic says false; everything else keeps the default and pays nothing
        // extra for the hook.
        [[nodiscard]] virtual bool PaintsBackground() const { return true; }

    public:
        /**
         * @brief Reports the effective child clipping policy used when placing and painting popups.
         * @return Whether the child clip rect bounds the descendants of this element.
         */
        [[nodiscard]] virtual bool ClipsChildren() const
        {
            return m_layout.clipChildren || m_layout.mode == UILayoutMode::Scroll;
        }

    protected:
        // The rectangle children are clipped to, in surface space. The default is the element's own rect; a control
        // that supports inset padding overrides it.
        [[nodiscard]] virtual NLS::Maths::Rect GetChildClipRect(const NLS::Maths::Rect& surfaceRect) const
        {
            return surfaceRect;
        }

        // Called immediately before and after this element's children paint. Both receive the element's own paint
        // context and its surface rect, so a mask can record its stack operations around exactly the child batches.
        // The pair is what a control needs to express a scope; OnPaint alone cannot, because it runs before children
        // and has no matching after-children point.
        //
        // Begin returns a token that is handed back to End. A control that failed to open its scope returns zero and
        // End must not close anything -- otherwise a mask nested past the depth cap would pop its parent's layer.
        virtual uint32_t OnPaintChildrenBegin(UiPaintContext&, const NLS::Maths::Rect&) const { return 0u; }
        virtual void OnPaintChildrenEnd(UiPaintContext&, const NLS::Maths::Rect&, uint32_t) const {}

        // Children are picked first. A visual can narrow the pickable area of its own bounds.
        virtual bool AcceptsLocalPick(NLS::Maths::Vector2) const { return true; }

        // What a completed click on this element means.
        //
        // Called from the target phase of event dispatch, after the element's own listeners have run -- so a
        // listener that already handled the event can call `event.Handled()` and suppress the default. The event's
        // type says what happened: a click, a key, a text input.
        virtual void OnDefaultAction(UIEvent& event);
        // A wheel gesture routed at this element or one of its descendants.
        // Returning true means the element consumed it and the offset changed.
        virtual bool HandleWheel(double delta);

    public:
        // Public entry point for the router; the behaviour stays overridable
        // behind HandleWheel so controls can keep it with their paint hooks.
        bool ApplyWheel(double delta) { return HandleWheel(delta); }

    protected:

        // Whether this element's children take part in the surface.
        //
        // A tree row that is collapsed keeps its children but does not show them. Every other kind of element
        // reveals its children whenever it is visible itself. The base answers from `IsExpanded()` only for tree
        // rows and true otherwise, so a subclass overriding this has to keep the three walks -- arrange, paint and
        // hit test -- agreeing, which is what this hook is for.
        [[nodiscard]] virtual bool ShouldRevealChildren() const;

        // ---- For subclasses -----------------------------------------------------

        // Marks the layout this element produced stale, so the next frame relayouts it and its subtree.
        void MarkLayoutDirty();

        // Marks cached paint geometry stale without a layout change -- a font atlas reloaded, a colour changed.
        void MarkPaintDirtyForElement();

        // Sets the element's type tag. A subclass passes its own so a document and a test can tell what they are
        // looking at without RTTI; it is descriptive, and no behaviour branches on it any more.
        void SetElementType(UIElementType type) { m_type = type; }

    public:

        // The element's node in the layout engine's tree, created on first call.
        //
        // The element owns it and Yoga owns what is inside it. A caller outside YogaLayoutEngine that reaches
        // for the node is stepping around the dirty tracking that keeps the tree consistent, which is why the
        // engine is the only intended user.
        [[nodiscard]] LayoutNode* GetLayoutNode() const { return m_layoutNode.get(); }
        // Creates the node if the element has none. Called by the engine while it walks the tree.
        void EnsureLayoutNode();

        // Reads the boxes the layout engine computed into the element tree, recursively.
        //
        // Called once after the engine resolves, not per element: the engine arrives at the same rectangles
        // by itself, and a per-element read would make each element's own subtree walk the tree a second
        // time. Hit testing and painting then both see the same rectangles, which is what keeps a click
        // landing on the row that is drawn under it.
        void ApplyComputedLayout();

        // Lays this element's subtree out against `surface` using the Yoga engine.
        //
        // The convenience for a caller that has a tree and a surface and no panel: a check, a document
        // preview, a one-off measure. A panel and a document own their own engine instead -- they reuse one
        // across frames so the dirty tracker has something to track -- but they end up in the same place,
        // which is why this cannot produce different geometry from them.
        void LayoutWith(NLS::Maths::Vector2 surface, float scale = 1.0f);

        UIEventCallbackHandle AddEventCallback(UIEventClass eventClass, UIEventCallback callback, bool capture = false);
        bool RemoveEventCallback(UIEventCallbackHandle handle);
        void InvokeEventCallbacks(EventBase& event, bool capture);

        UIEventListenerHandle AddEventListener(UIEventType type, EventHandler handler, bool capture = false);
        bool RemoveEventListener(UIEventListenerHandle handle);
        // Rebinds a declaratively built panel while retaining the element's live interaction state.
        void ReplaceDeclaredListeners(UIElement& declaration) { m_events.ReplaceListeners(declaration.m_events); }
        void InvokeEventListeners(UIEvent& event, bool capture);
        void PerformDefaultAction(UIEvent& event);

        void BuildDrawSnapshot(NLS::UI::UIDrawSnapshot& snapshot) const;
        // Same walk, with an explicit choice about the job system. Serial is what a measurement or a test asks for;
        // Auto lets a wide subtree paint its children concurrently when a job system is initialized.
        void BuildDrawSnapshot(NLS::UI::UIDrawSnapshot& snapshot, UIPaintSchedule schedule) const;

        // Builds a snapshot with a view transform applied to this subtree.
        //
        // What a graph canvas needs and what the plain overload cannot express: the elements beneath this one are
        // laid out in canvas coordinates by ordinary Yoga, and the transform is what puts them on the surface. The
        // caller is responsible for the clip -- a canvas showing part of a larger plane has to cut off what falls
        // outside, and only the caller knows the surface it was given.
        //
        // Applied at paint time rather than by rewriting the children's layout. A canvas that transformed its
        // children's rectangles would relayout its whole subtree on every pan, which for a graph of thousands of
        // nodes is the work a view transform exists to avoid.
        void BuildDrawSnapshot(NLS::UI::UIDrawSnapshot& snapshot,
            NLS::Maths::Vector2 canvasOrigin, float canvasZoom) const;
        void BuildDrawSnapshot(NLS::UI::UIDrawSnapshot& snapshot,
            NLS::Maths::Vector2 canvasOrigin, float canvasZoom, UIPaintSchedule schedule) const;

    private:
        friend struct UIParallelPaintJob;

        /// @brief Revisit the branch without invalidating descendant selectors or inherited values.
        void MarkStylePathDirty();

        // Paints this element and its descendants into `context`.
        //
        // The inherited clip and depth used to be separate arguments, and every piece of ancestor state added
        // another one -- which is what UiPaintContext exists to stop. The depth a child paints at, the clip it
        // must stay inside and the opacity it is composited at are all read from the context now, and the element
        // descends by asking for a context for its child rather than by passing numbers alongside the snapshot.
        [[nodiscard]] const UIStyle& CurrentStyle() const
        {
            static const UIStyle defaultStyle{};
            return m_style != nullptr ? *m_style : defaultStyle;
        }
        /**
         * @brief Gets the authored layer without importing values from matching rules.
         * @return The element's writable base style.
         */
        UIStyle& EnsureAuthoredStyle();

        /**
         * @brief Updates one property in both style layers while preserving other resolved values.
         * @param change Property setter to apply.
         */
        template<typename Function>
        void ApplyAuthoredStyleChange(Function && change);

        void BuildDrawSnapshotInternal(UiPaintContext& context) const;

        // ---- Own-paint block cache -------------------------------------------------
        //
        // Everything this element itself emits -- background, border, OnPaint content, focus ring and text runs --
        // is cached as a small block. A dirty frame still walks the tree, but a clean element appends its cached
        // geometry instead of re-tessellating it, so an animation or a caret move only rebuilds the elements whose
        // paint version changed. Child geometry is not part of the block; it is painted by the normal descent.
        struct UIPaintBlockKey
        {
            UIClipRect inheritedClip{};
            bool hasInheritedClip = false;
            NLS::Maths::Vector2 layoutOrigin{};
            float inheritedOpacity = 1.0f;
            UITransform2D inheritedTransform{};
            UiPaintContext::Transform activeTransform{};
            bool hasActiveTransform = false;
            NLS::Maths::Rect surfaceRect{};
            uint32_t depth = 0u;
            uint32_t maskStackIndex = UIMaskStackNone;
            uint32_t stencilLayerCount = 0u;
            uint64_t maskSignature = 0u;
            uint64_t paintVersion = 0u;

            [[nodiscard]] bool operator==(const UIPaintBlockKey& other) const
            {
                return inheritedClip.left == other.inheritedClip.left &&
                    inheritedClip.top == other.inheritedClip.top &&
                    inheritedClip.right == other.inheritedClip.right &&
                    inheritedClip.bottom == other.inheritedClip.bottom &&
                    hasInheritedClip == other.hasInheritedClip &&
                    layoutOrigin.x == other.layoutOrigin.x && layoutOrigin.y == other.layoutOrigin.y &&
                    inheritedOpacity == other.inheritedOpacity &&
                    inheritedTransform.translation.x == other.inheritedTransform.translation.x &&
                    inheritedTransform.translation.y == other.inheritedTransform.translation.y &&
                    inheritedTransform.scale.x == other.inheritedTransform.scale.x &&
                    inheritedTransform.scale.y == other.inheritedTransform.scale.y &&
                    inheritedTransform.rotation == other.inheritedTransform.rotation &&
                    activeTransform.origin.x == other.activeTransform.origin.x &&
                    activeTransform.origin.y == other.activeTransform.origin.y &&
                    activeTransform.zoom == other.activeTransform.zoom &&
                    hasActiveTransform == other.hasActiveTransform &&
                    surfaceRect.x == other.surfaceRect.x && surfaceRect.y == other.surfaceRect.y &&
                    surfaceRect.width == other.surfaceRect.width &&
                    surfaceRect.height == other.surfaceRect.height &&
                    depth == other.depth &&
                    stencilLayerCount == other.stencilLayerCount &&
                    maskSignature == other.maskSignature &&
                    paintVersion == other.paintVersion;
            }
        };

        struct UIPaintBlock
        {
            std::vector<UIDrawVertex> vertices;
            std::vector<uint32_t> indices;
            std::vector<UIClipRect> clips;
            std::vector<UIDrawBatch> batches;
            std::vector<UIDrawTextRun> textRuns;
            // Resolved layers of the inherited mask stack when the block was captured. Re-interned on reuse so the
            // batches point at the current snapshot's stack table instead of the one they were built against.
            std::vector<UIDrawMaskLayer> inheritedMaskLayers;
        };

        struct UISubtreeBlock
        {
            // Local snapshot of the element and its descendants, with indices rebased to the block start. Masks are
            // kept local; MergeDrawSnapshots re-interns them into the consuming snapshot.
            NLS::UI::UIDrawSnapshot snapshot;
            uint32_t nodeCount = 0u;
            uint32_t visibleNodeCount = 0u;
            uint32_t parallelPaintJobCount = 0u;
        };

        [[nodiscard]] UIPaintBlockKey BuildPaintBlockKey(const UiPaintContext& context,
            const NLS::Maths::Rect& surfaceRect, const UITransform2D& cumulativeTransform) const;
        [[nodiscard]] bool CanReuseOwnPaint(const UIPaintBlockKey& key) const;
        void AppendOwnPaintBlock(NLS::UI::UIDrawSnapshot& snapshot) const;
        [[nodiscard]] bool StoreOwnPaintBlock(const NLS::UI::UIDrawSnapshot& snapshot, size_t firstBatch,
            size_t firstVertex, size_t firstIndex, size_t firstClip, size_t firstTextRun,
            UIPaintBlockKey key) const;
        void AppendSubtreeBlock(NLS::UI::UIDrawSnapshot& snapshot) const;
        [[nodiscard]] bool StoreSubtreeBlock(const NLS::UI::UIDrawSnapshot& snapshot, size_t firstBatch,
            size_t firstVertex, size_t firstIndex, size_t firstClip, size_t firstTextRun,
            size_t firstMaskLayer, size_t firstMaskStack, uint32_t initialNodeCount,
            uint32_t initialVisibleNodeCount, uint32_t initialParallelJobCount, UIPaintBlockKey key) const;

        mutable std::unique_ptr<UIPaintBlock> m_paintBlock;
        mutable UIPaintBlockKey m_paintBlockKey;
        mutable bool m_hasPaintBlock = false;
        uint64_t m_paintVersion = 1u;

        mutable std::unique_ptr<UISubtreeBlock> m_subtreeBlock;
        mutable UIPaintBlockKey m_subtreeBlockKey;
        mutable bool m_hasSubtreeBlock = false;
        bool m_subtreePaintCacheEnabled = false;
        uint64_t m_subtreePaintVersion = 1u;

        // The order in which this element's children are painted: ascending z-index, document order for equal
        // z-indexes. Hit testing walks the same order in reverse, so the element that paints on top is the one a
        // pointer hits. Returned as indices rather than pointers so the caller keeps ownership of the child list.
        [[nodiscard]] std::vector<size_t> ChildPaintOrder() const;

        // The element's name, which a document and a reconciler identify it by. Serializable.
        PROPERTY(DisplayName("Name"), Getter(GetName), Setter(SetName))
        std::string m_name;

        // Authored data binding metadata, carried from NXML so a host can bind a
        // document tree without maintaining a second name-to-path table.
        std::string m_bindingPath;

        std::string m_className;
        std::vector<std::string> m_classes;
        UIUsageHints m_usageHints = UIUsageHints::None;
        UIElementType m_type = UIElementType::Panel;
        UIPickingMode m_pickingMode = UIPickingMode::Position;
        bool m_focusable = false;
        bool m_focusableSpecified = false;
        int32_t m_tabIndex = 0;
        std::shared_ptr<const UIStyleRule> m_inlineStyleRule;
        bool m_delegatesFocus = false;
        std::string m_tooltip;
        std::unique_ptr<UIScheduler> m_scheduler;
        std::unique_ptr<EventCallbackRegistry> m_eventCallbacks;
        UITransform2D m_transform{};
        UIRenderData m_renderData{};
        UIAccessibilityRole m_accessibilityRole = UIAccessibilityRole::None;
        std::string m_accessibilityLabel;
        std::string m_accessibilityHint;
        NLS::Guid m_nodeGuid = NLS::Guid::Empty();
        uint32_t m_generation = 1u;
        UIElement* m_parent = nullptr;
        std::vector<std::unique_ptr<UIElement>> m_children;
        // The authored base (what a caller set) and the resolved output (what the paint/layout passes read). A sheet
        // resolves from the base every frame, so a rule that stops matching reverts instead of sticking.
        UILayoutParams m_authoredLayout;
        std::unique_ptr<UIStyle> m_authoredStyle;
        UILayoutParams m_layout;
        std::unique_ptr<UIStyle> m_style;
        std::unique_ptr<UIStyle> m_styleTransitionFrom;
        double m_styleTransitionStart = 0.0;
        NLS::UI::UIRenderEffect m_renderEffect {};
        NLS::Maths::Rect m_layoutRect;
        NLS::Maths::Vector2 m_measuredSize;
        // The element's box in the layout engine's tree. Yoga owns the node's contents and its place among its
        // siblings; the element owns the node's lifetime, which is what keeps a destroyed element from leaving
        // a dangling node inside its parent. Created on first use because elements without layout work do not need one.
        std::unique_ptr<LayoutNode> m_layoutNode;
        bool m_layoutDirty = true;
        bool m_paintDirty = true;
        bool m_subtreePaintDirty = true;
        bool m_styleDirty = true;
        bool m_localStyleDirty = true;
        bool m_selected = false;
        bool m_checked = false;
        // Whether a tree row has its subtree open. It lives on the base because a document restores it and a panel
        // reads it through an element, but only a TreeNode gives it meaning -- a plain container reveals whatever it
        // holds. Serialized, because a saved hierarchy comes back with the branches the user left open.
        //
        // A leaf that is not a tree row can still have this set; SetExpanded on anything else is inert rather than
        // wrong, since ShouldRevealChildren is what decides whether it matters.
        PROPERTY(DisplayName("Expanded"), Getter(IsExpanded), Setter(SetExpanded))
        bool m_expanded = false;

        bool m_hovered = false;
        bool m_pressed = false;
        bool m_focused = false;
        uint64_t m_identity = 0u;

        uint64_t m_fontAssetId = 0u;
        uint16_t m_fontPixelSize = 16u;
        bool m_invalid = false;
        // The scroll position, as a plain member rather than a heap block per element. It is one Vector2 that only a
        // scrolling container reads, and a unique_ptr for it cost an allocation on every element in the tree.
        NLS::Maths::Vector2 m_scrollOffset { 0.0f, 0.0f };

        // The element's listeners. Held as a dispatcher rather than inline: what an element IS -- identity,
        // children, layout params, style -- is the part the tree is built from, and a registration table is
        // a thing any object could hold. The dispatcher runs the listeners; the default action stays here,
        // because it reads the element's own type and style.
        NLS::UI::EventDispatcher m_events;
    };

    // Chooses which containers get a subtree paint block. The policy is greedy and disjoint: starting below the root,
    // the first container with at least two children and a minimum node count is enabled and its descendants are not
    // considered. Subtrees that can paint from wall-clock time (text fields) are skipped and their children examined
    // instead. Callers invoke this when a tree is attached; a control that can paint from time disables an ancestor's
    // block when it is added later.
    NLS_UI_API void ConfigureAutomaticSubtreePaintCache(UIElement& root, bool enabled = true);
}
