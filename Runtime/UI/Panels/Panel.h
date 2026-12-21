#pragma once

#include "UI/Core/UIElement.h"
#include "UI/Layout/UICommon.h"
#include "UI/UIDef.h"
#include "UI/Core/VisualPanel.h"

#include <any>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace NLS::UI
{
// A panel that behaves like a window: it can be opened, closed and focused, and it owns a chunk of content.
//
// This is not the host's window. The old panel type wrapped an ImGui window and everything it drew went into
// that window's draw list; there is no such thing now, because the UI framework produces a draw snapshot and
// the host decides where to put it. What a panel keeps here is the part that was the panel's own -- whether
// it is open, whether it has focus, what it is called, and what it contains -- and the host keeps the rest.
//
// Keeping the two apart is what lets a panel be tested without a window system, and what lets the same panel
// appear in an editor dock or in a runtime canvas.
enum class EPanelDock : uint8_t
{
    // The panel is a document area: it takes the remainder of the layout and is not resizable by the user.
    Center,
    Left,
    Right,
    Top,
    Bottom,
    // The panel floats over the others: a dialog, a picker, a menu. It gets its own rectangle rather than a
    // slot in the dock, and closing it does not reflow the panels around it.
    Floating
};

struct PanelSpec
{
    std::string name;
    // A stable identity for the panel, used for focus and for keeping the user's layout across a reload.
    // Separate from `name` because the name is shown and can be translated, while this must not change.
    std::string identity;
    EPanelDock dock = EPanelDock::Center;
    bool opened = true;
    // A panel that cannot be closed by the user. A scene view, for example: closing it would leave the editor
    // with nothing to look at, and the menu that closes it is a menu item, not the window's own control.
    bool closable = true;
    // Minimum size the panel may be resized to. Zero means the panel has no floor.
    NLS::Maths::Vector2 minSize{0.0f, 0.0f};
    NLS::Maths::Vector2 maxSize{0.0f, 0.0f};
    // Top or bottom chrome can reserve a fixed number of logical points.
    float fixedHeight = 0.0f;
    bool persistLayout = true;
    // Whether the host draws its title strip around a floating panel. A window-like dialog keeps it
    // because that is where it is grabbed and moved back into the dock; a popup menu turns it off so
    // its rows get the whole rectangle it asked for.
    bool showTitleStrip = true;
    /// @brief Stable identity of a preferred workspace tab group, with dock as the fallback.
    std::string dockWith;
    /// @brief Initial floating dimensions in points. Zero axes use the host default.
    NLS::Maths::Vector2 floatingSize{};
};

// What a panel reports when its state changes. Called after the change, not before, so a handler that reads
// the panel sees the new state.
using PanelStateChanged = std::function<void()>;

// A panel's state and content, and nothing about how it is presented.
//
// The content is a Core element tree. A panel that builds its content returns it from BuildContent; the host
// arranges it against the rectangle it gave the panel and paints the resulting snapshot. That is the same
// path the toolbars and status bars already take, which is why a panel needed no new drawing code.
class PanelRegistry;
class GenericMenu;

class NLS_UI_API Panel
{
public:
    explicit Panel(PanelSpec spec = {});
    virtual ~Panel();

    Panel(const Panel&) = delete;
    Panel& operator=(const Panel&) = delete;

    [[nodiscard]] const PanelSpec& GetSpec() const { return m_spec; }
    [[nodiscard]] const std::string& GetName() const { return m_spec.name; }
    [[nodiscard]] const std::string& GetIdentity() const { return m_spec.identity; }
    [[nodiscard]] EPanelDock GetDock() const { return m_spec.dock; }
    /**
     * @brief Returns the dock declared when the panel was created.
     * @return Original placement before layout restoration or user moves.
     */
    [[nodiscard]] EPanelDock GetDefaultDock() const { return m_defaultDock; }

    // Renames the panel. The identity does not change, so a rename does not lose the user's layout or a
    // reference another panel holds.
    void SetName(std::string name);
    void SetDock(EPanelDock dock);

    void Open();
    void Close();
    // Changes visibility without treating it as the user closing the panel: a host hiding a panel while it
    // computes something must not run the close handlers.
    void SetOpened(bool opened);
    [[nodiscard]] bool IsOpened() const { return m_spec.opened; }

    void Focus();
    [[nodiscard]] bool IsFocused() const { return m_focused; }
    // Focus is not owned by the panel. The host knows which panel the pointer and keyboard are on, and it tells
    // the others they are not focused; a panel that decided this itself would need to see the whole layout.
    void SetFocused(bool focused);

    // The rectangle the host gave this panel, in surface coordinates. Empty until the host arranges it.
    [[nodiscard]] const NLS::Maths::Rect& GetRect() const { return m_rect; }
    void SetRect(NLS::Maths::Rect rect);

    // The floating dock window this panel belongs to, as a host-owned key. Empty means the panel floats
    // alone. Shared keys turn several floating panes into tabs of one window, which is what lets a
    // floating layout survive the next frame and a restart without splitting every pane into its own
    // window.
    [[nodiscard]] const std::string& GetFloatingGroup() const { return m_floatingGroup; }
    void SetFloatingGroup(std::string group) { m_floatingGroup = std::move(group); }

    // A tab marker for content that has not been saved. Dock tabs paint it as a trailing '*'; a native
    // floating window puts it in its title.
    [[nodiscard]] bool HasUnsavedChanges() const { return m_hasUnsavedChanges; }
    void SetHasUnsavedChanges(bool value) { m_hasUnsavedChanges = value; }

    // HostView lock: a lockable panel stops following the global selection while locked.
    // The dock shows the lock button for the selected pane only when the panel reports it.
    [[nodiscard]] virtual bool IsLockable() const { return false; }
    [[nodiscard]] bool IsLocked() const { return m_locked; }
    void SetLocked(bool locked)
    {
        if (m_locked == locked)
            return;
        m_locked = locked;
        MarkContentDirty();
        OnLockChanged(m_locked);
    }

    // DataModeController: a window can present the same data in several modes (the Inspector
    // uses Normal / Debug / Debug Internal). The dock shows a switch button when a panel has more than
    // one mode, and the panel owns what each mode means.
    [[nodiscard]] virtual uint32_t GetDataModeCount() const { return 1u; }
    [[nodiscard]] virtual std::string GetDataModeName(uint32_t /*index*/) const { return {}; }
    [[nodiscard]] virtual uint32_t GetDataMode() const { return m_dataMode; }
    bool SetDataMode(uint32_t mode)
    {
        if (mode >= GetDataModeCount())
            return false;
        const uint32_t previous = GetDataMode();
        if (previous == mode)
            return true;
        m_dataMode = mode;
        MarkContentDirty();
        OnDataModeChanged(previous, mode);
        return true;
    }

    [[nodiscard]] bool IsHovered() const { return m_hovered; }
    [[nodiscard]] bool WantsTextInput() const;
    /**
     * @brief Returns the caret of the focused text field on this surface.
     * @return Logical panel coordinates, empty when there is no editing field.
     */
    [[nodiscard]] Maths::Rect GetTextInputRect() const;
    [[nodiscard]] UIElement* GetHoveredElement() const;
    [[nodiscard]] bool HasPointerCapture() const;
    [[nodiscard]] bool HasPointerCapture(uint32_t pointerId) const;
    /** @brief Reports whether this panel needs continuous mouse motion across window edges.
     * @return True for an open panel with a wrapping pointer capture.
     */
    [[nodiscard]] bool WantsPointerWrap() const;
    [[nodiscard]] bool HasActivePointerInteraction() const;
    [[nodiscard]] bool HasActivePointerInteraction(uint32_t pointerId) const;
    void SetHovered(bool hovered);

    // Whether the user may close this panel. A non-closable panel still honours Close() from code, because a
    // host closing it is a decision the user's permission does not cover.
    [[nodiscard]] bool IsClosable() const { return m_spec.closable; }

    /**
     * @brief Ask whether a user-initiated close may proceed.
     * @return False to veto the close and keep the panel and its window.
     * @note Code that closes a panel deliberately (a host closing it, Close()) does not consult this.
     */
    [[nodiscard]] virtual bool CanClose() { return true; }

    // Callbacks the host installs to learn that the panel opened or was closed. Returned by reference so a
    // host can clear them without a second API.
    [[nodiscard]] PanelStateChanged& OnOpened() { return m_onOpened; }
    [[nodiscard]] PanelStateChanged& OnClosed() { return m_onClosed; }

    /// @brief Request a structural rebuild on the next content pass.
    void MarkContentDirty();

    /// @brief Poll data sources and service work that continues while the tree is retained.
    virtual void PrepareContent() {}

    /**
     * @brief Synchronize dependencies before painting or embedding this panel.
     * @return Current structural revision, including changes made during preparation.
     */
    [[nodiscard]] uint64_t SynchronizeContent();

    /** @brief Called once when a tab drag actually starts. */
    virtual void OnTabDragging() {}
    /** @brief Called when the panel is added to a tab strip. */
    virtual void OnAddedAsTab() {}
    /** @brief Called before the panel leaves a tab strip. */
    virtual void OnBeforeRemovedAsTab() {}
    /** @brief Called when the panel's tab is detached from its dock. */
    virtual void OnTabDetached() {}
    /** @brief Called when the panel becomes the only pane of a new window. */
    virtual void OnTabNewWindow() {}

    /** @brief Creates and registers a tab using its requested layout identity. */
    using TabFactory = std::function<Panel&(const std::string&)>;

    /**
     * @brief Enables additional instances of this panel.
     * @param factory Creates a panel with the supplied unique name and identity.
     */
    void SetTabFactory(TabFactory factory) { m_tabFactory = std::move(factory); }

    /**
     * @brief Retrieves the panel's additional-instance factory.
     * @return An empty function for single-instance panels.
     */
    [[nodiscard]] const TabFactory& GetTabFactory() const { return m_tabFactory; }

    /** @brief Whether the pane may be maximized. */
    [[nodiscard]] virtual bool CanMaximize() const { return true; }

    /**
     * @brief Let the panel append entries to its window's tab menu.
     * @param menu Menu owned by the dock; the panel adds items and submenus to it.
     */
    virtual void OnDisplayWindowMenu(GenericMenu& /*menu*/) {}

    /** @brief Extra tab-strip button a panel contributes. */
    struct WindowActionButton
    {
        std::string id;
        std::string glyph;
        // Icon catalog id drawn instead of `glyph` when the host can resolve icons.
        std::string iconId;
        std::string tooltip;
        std::function<void()> onClick;
        // WindowAction model: width reserves the button, menuPath adds a window-menu row,
        // validateHandler hides it, and priority orders both the strip and the menu.
        float width = 16.0f;
        std::string menuPath;
        int priority = 0;
        std::function<bool()> validate;
        // A toggled action paints its pressed background, like the lock button.
        bool active = false;
    };
    /** @brief Return the tab-strip buttons this panel contributes to its selected tab. */
    [[nodiscard]] virtual std::vector<WindowActionButton> GetWindowActions() const { return {}; }

    // Host-facing wrapper used by a GUIView. It keeps the panel's own build/dispatch contract.
    bool BuildFrameAt(float width, float height, uint64_t frameId, NLS::UI::UIDrawSnapshot& output);
    // The two Repaint/Render halves. Repaint updates content, layout and the retained
    // command stream; Render only replays what Repaint produced.
    bool RepaintAt(float width, float height, uint64_t frameId, NLS::UI::UIDrawSnapshot& output);
    // Re-layouts and redraws the existing content tree without calling BuildContent.
    bool RepaintExistingContentAt(float width, float height, uint64_t frameId, NLS::UI::UIDrawSnapshot& output);
    void Render(const std::function<void(const NLS::UI::UIRenderCommand&)>& visitor);
    [[nodiscard]] VisualPanel* GetVisualPanel();
    void SetStyleSheet(std::shared_ptr<const UIStyleSheet> styleSheet);
    [[nodiscard]] const std::shared_ptr<const UIStyleSheet>& GetStyleSheet() const { return m_styleSheet; }
    bool DispatchAt(const struct UIInputEvent& input);
    /**
     * @brief Whether the last key event dispatched here was consumed by a control.
     * @return True only when a control acted on the key; false when it merely reached the panel.
     * @note A panel that only receives a key (a row, an empty region) leaves it for the host's
     * shortcuts. Callers must not treat dispatch success as consumption.
     */
    [[nodiscard]] bool WasLastKeyConsumed() const;
    void CancelInputAt();
    // Routes the hovered element's style cursor out to the host. The panel keeps
    // the callback because its input router is created with the first surface.
    void SetCursorChangedCallback(std::function<void(UICursor)> callback);
    [[nodiscard]] UICursor GetHoveredCursor() const;
    /**
     * @brief Resolve the cursor under a stationary pointer without dispatching input.
     * @param position Pointer position in panel-local points.
     * @return Cursor of the frontmost control, including open dropdown rows.
     */
    [[nodiscard]] UICursor GetCursorAt(NLS::Maths::Vector2 position) const;

    /**
     * @brief Create the tree on first presentation, a size change or structural invalidation.
     * @param width Available width in points.
     * @param height Available height in points.
     * @return The new root, or null to leave the surface empty.
     */
    [[nodiscard]] virtual std::unique_ptr<UIElement> BuildContent(float width, float height);

    // The number the host uses to keep this panel's content identity stable across frames. Panels that rebuild
    // content need their elements to keep the same identity, or the host's cross-frame state -- scroll
    // position, selection, caret -- is lost every frame.
    [[nodiscard]] uint64_t GetContentIdentity() const { return m_contentIdentity; }

protected:
    /// @brief Focus an element after its containing tree has been synchronized.
    /// @param identity Stable identity of the requested element.
    void RequestContentFocus(uint64_t identity) { m_requestedContentFocus = identity; }

    /**
     * @brief Update live controls on an unchanged surface before layout and painting.
     * @param root The current tree. Call MarkContentDirty if its structure must be rebuilt.
     * @param width Available width in points.
     * @param height Available height in points.
     */
    virtual void UpdateContent(UIElement& root, float width, float height) {}

    /**
     * @brief Track values read by BuildContent from sources without change notifications.
     * @param values Equality-comparable inputs in stable order during PrepareContent.
     * @note Prefer a model revision over copying a large collection.
     */
    template<typename... T>
    void ObserveContent(const T&... values)
    {
        if (m_synchronizing)
            (ObserveValue(values), ...);
    }

    // Where a derived panel puts its own work when the state changes. Called after the state is updated.
    virtual void OnOpenChanged(bool opened);
    virtual void OnFocusChanged(bool focused);
    virtual void OnLockChanged(bool /*locked*/) {}
    virtual void OnDataModeChanged(uint32_t /*previous*/, uint32_t /*mode*/) {}

private:
    template<typename T>
    void ObserveValue(const T& value)
    {
        using Value = std::conditional_t<std::is_convertible_v<const T&, std::string_view>, std::string, T>;
        if (m_nextDependency == m_dependencies.size())
            m_dependencies.emplace_back();
        auto& slot = m_dependencies[m_nextDependency++];
        const auto* previous = std::any_cast<Value>(&slot);
        if (!previous || !(*previous == value))
        {
            slot.emplace<Value>(value);
            MarkContentDirty();
        }
    }

    uint64_t m_contentRevision = 1;
    uint64_t m_builtContentRevision = 0;
    float m_builtContentWidth = 0.0f;
    float m_builtContentHeight = 0.0f;
    std::vector<std::any> m_dependencies;
    size_t m_nextDependency = 0;
    bool m_synchronizing = false;

    // The one place visibility changes, so that the two public entries -- the user's Close and the host's
    // SetOpened -- cannot drift apart in what they run.
    void CloseInternal(bool runCloseHandlers, bool opened = false);

    friend class PanelRegistry;
    struct ContentSurface;
    std::unique_ptr<ContentSurface> m_surface;
    std::shared_ptr<const UIStyleSheet> m_styleSheet;
    std::function<void(UICursor)> m_cursorChangedCallback;
    bool BuildLocalFrame(float width, float height, uint64_t frameId, UIDrawSnapshot& output);
    bool DispatchLocal(const struct UIInputEvent& input);
    void CancelLocalInput();

    PanelRegistry* m_registry = nullptr;
    PanelSpec m_spec{};
    EPanelDock m_defaultDock = m_spec.dock;
    mutable std::string m_nameBuffer;
    std::string m_floatingGroup;
    TabFactory m_tabFactory;
    NLS::Maths::Rect m_rect{};
    bool m_focused = false;
    bool m_hovered = false;
    bool m_hasUnsavedChanges = false;
    bool m_locked = false;
    uint32_t m_dataMode = 0u;
    uint64_t m_contentIdentity = 0u;
    uint64_t m_requestedContentFocus = 0u;
    PanelStateChanged m_onOpened;
    PanelStateChanged m_onClosed;
};

// The panels a host owns, and their order.
//
// Deliberately not a layout engine: it holds the panels and answers which one is focused, which is the part
// every host needs. Arranging them -- splitting the surface into a centre and side docks -- belongs to the
// host, because how a panel is placed depends on what the host is: an editor docks, a runtime canvas does not.
class NLS_UI_API PanelRegistry
{
public:
    PanelRegistry();
    ~PanelRegistry();

    PanelRegistry(const PanelRegistry&) = delete;
    PanelRegistry& operator=(const PanelRegistry&) = delete;

    // Takes ownership. Returns a reference the caller keeps; the registry never deletes a panel while a
    // caller could still be holding it, because panels live as long as the registry.
    Panel& Add(std::unique_ptr<Panel> panel);

    // Looks a panel up by its identity. Linear because a host has tens of panels, not thousands, and a map
    // would cost more to maintain than the loop costs to run.
    [[nodiscard]] Panel* Find(std::string_view identity);
    [[nodiscard]] const Panel* Find(std::string_view identity) const;

    [[nodiscard]] Panel* GetFocused();
    /** @brief Locates the panel that owns the current pointer gesture.
     * @param pointerId Pointer to look up, defaulting to the mouse.
     * @return The open panel holding capture, or null if none does.
     */
    [[nodiscard]] Panel* GetPointerCapture(uint32_t pointerId = 0u) const;
    void SetFocused(std::string_view identity);
    // Clears focus without assigning it. The host calls this when focus leaves the panels entirely, for
    // example when a modal opens.
    void ClearFocus();

    [[nodiscard]] const std::vector<std::unique_ptr<Panel>>& GetPanels() const { return m_panels; }

    // Tells every open panel to visit, in the order they were added.
    void ForEachOpen(const std::function<void(Panel&)>& visit);

    // Drops a panel by identity, returning whether one was there.
    //
    // The registry owns the panels, so dropping one destroys it. A caller that kept a reference -- a host's label
    // map, a menu item -- must forget it in the same breath, which is why this reports what it did: a caller that
    // cannot tell a removal from a no-op will keep a dangling reference.
    //
    // Focus moves to nothing rather than to a neighbour. Which panel the user expects to be focused next is a host
    // decision, and inventing one here would make a docked editor and a floating one behave differently for a
    // reason neither asked for.
    [[nodiscard]] bool Remove(std::string_view identity);

    // Drops every panel.
    void Clear();

    // How many panels the registry holds, open and closed.
    [[nodiscard]] size_t GetPanelCount() const { return m_panels.size(); }

private:
    std::vector<std::unique_ptr<Panel>> m_panels;
    std::string m_focusedIdentity;
};
} // namespace NLS::UI
