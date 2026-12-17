#pragma once

#include "Panels/SceneViewOverlayLayout.h"
#include <UI/Core/UIElement.h>
#include <UI/Panels/Panel.h>
#include <Reflection/RuntimeMetaProperties.h>
#include "Project/Editor/Overlays/Overlay.generated.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace NLS::Editor
{
// Viewport and frame are panel-local. Children of the frame use content-local coordinates.
struct OverlayFrame
{
    Maths::Rect viewport;
    Maths::Rect frame;
    Maths::Rect content;
};

// An overlay that wants the canvas to arrange its toolbar elements declares an axis and
// returns individual items.
enum class OverlayToolbarAxis : uint8_t
{
    None,
    Horizontal,
    Vertical
};

struct OverlayDescriptor
{
    std::string id;
    std::string displayName;
    std::string collapsedLabel;
    SceneViewOverlayDock defaultDock = SceneViewOverlayDock::TopToolbar;
    SceneViewOverlayLayoutMode layout = SceneViewOverlayLayoutMode::Panel;
    Maths::Vector2 preferredSize{};
    Maths::Vector2 minSize{24.0f, 22.0f};
    Maths::Vector2 maxSize{4096.0f, 4096.0f};
    Maths::Rect dragHandle{};
    float headerHeight = 0.0f;
    bool folded = false;
    bool drawFrame = false;
    bool headerActions = false;
    // Floating and docked overlays both resize; the layout stores the user size.
    bool resizable = false;
    // Attribute fields the editor chrome and menu consume.
    std::string ussName;
    // Icon id from the editor icon catalog; empty falls back to the text label.
    std::string icon;
    SceneViewOverlaySection defaultSection = SceneViewOverlaySection::Before;
    // -1 means "no explicit index"; the layout keeps the section's append position.
    int defaultDockIndex = -1;
    bool defaultDisplay = true;
    int menuPriority = -100000;
    std::string menuGroup;
    // The overlay menu lists user-controlled overlays. The overlay menu itself is not a menu
    // entry, and an overlay that must stay reachable (the menu button) opts out of Hide.
    bool menuEntry = true;
    bool hideable = true;
    // Transient overlays are popups: the canvas never docks them, and the catalog opens them
    // at the pointer instead of toggling visibility.
    bool transient = false;
};

class OverlayCanvas;

// Maps the DockZone/DockPosition/Layout values carried by OverlayAttribute to the editor
// placement enums. Kept beside the descriptor so every overlay constructor merges its
// overlay-specific fields (header height, frame flags, drag rect) with one shared mapping.
[[nodiscard]] SceneViewOverlayDock OverlayDockFromAttribute(int dockZone);
[[nodiscard]] SceneViewOverlayLayoutMode OverlayLayoutFromAttribute(int layout);
[[nodiscard]] OverlayDescriptor MakeOverlayDescriptor(const NLS::meta::OverlayAttribute* attribute,
                                                      OverlayDescriptor overlaySpecific = {});

// One instance per eligible window, kept alive while hidden and across UI reconciliation.
//
// Overlays are discovered and constructed through reflection: the class is reflected by
// MetaParser, the default constructor is registered by TypeInfo<T>::Register, and the per-type
// ReflectionBase cast lets OverlayCanvas recover an Overlay* from the concrete Variant.
CLASS(Overlay)
{
public:
    GENERATED_BODY()

    Overlay() = default;
    explicit Overlay(OverlayDescriptor descriptor) : m_descriptor(std::move(descriptor)) {}
    virtual ~Overlay() = default;

    // Called once after reflection constructs the concrete type and before OnCreated/Add.
    // Returning false means the overlay is not applicable to this window and the canvas
    // destroys the instance.
    virtual bool Initialize(UI::Panel & panel, const NLS::meta::OverlayAttribute& attribute) = 0;

    const OverlayDescriptor& GetDescriptor() const { return m_descriptor; }
    // The owning canvas, assigned when Add accepts the instance and cleared on Remove. Overlays
    // that need canvas-level UI (the overlay catalog) use this instead of a factory back-pointer.
    void SetCanvas(OverlayCanvas * canvas)
    {
        m_canvas = canvas;
    }
    [[nodiscard]] OverlayCanvas* GetCanvas() const
    {
        return m_canvas;
    }
    virtual void OnCreated() {}
    virtual void OnWillBeDestroyed() {}
    virtual void CancelInteraction() {}
    virtual bool HasActiveInteraction() const { return false; }
    virtual void OnContentHidden() { CancelInteraction(); }
    virtual bool IsAvailable() const { return true; }
    /**
     * @brief Allows the host to keep this overlay when its view state is unchanged.
     * @return False for overlays with additional per-frame work or untracked state.
     */
    [[nodiscard]] virtual bool CanRetainContent() const
    {
        return false;
    }
    virtual Maths::Vector2 GetPreferredSize(Maths::Rect) const { return m_descriptor.preferredSize; }
    virtual std::string GetDisplayName() const { return m_descriptor.displayName; }
    // Toolbar content interface. Items set their own size; the canvas owns spacing and
    // alignment along the axis. Returning an empty list keeps the self-laid-out content path.
    [[nodiscard]] virtual OverlayToolbarAxis GetToolbarAxis() const
    {
        return OverlayToolbarAxis::None;
    }
    [[nodiscard]] virtual std::vector<std::unique_ptr<UI::UIElement>> CreateToolbarItems(const OverlayFrame&)
    {
        return {};
    }
    /// @brief Builds content for a panel or an expanded launcher.
    /// @param frame Layout of the panel content.
    /// @return Panel root, using the declared toolbar axis for item-based overlays.
    virtual std::unique_ptr<UI::UIElement> CreatePanelContent(const OverlayFrame& frame);

    /// @brief Measures and arranges the toolbar children in one pass.
    /// @param frame Content area available to the item factory.
    /// @param axis Direction selected by the container.
    /// @return Toolbar root with its measured size, or null when there are no items.
    [[nodiscard]] std::unique_ptr<UI::UIElement> BuildToolbar(const OverlayFrame& frame, OverlayToolbarAxis axis);
    virtual void AppendPopup(UI::UIElement&, const OverlayFrame&) {}

protected:
    // Overlay-specific construction data (header height, frame flags, drag rect) is merged
    // with the reflected attribute in Initialize.
    void SetDescriptor(OverlayDescriptor descriptor)
    {
        m_descriptor = std::move(descriptor);
    }

private:
    OverlayDescriptor m_descriptor;
    OverlayCanvas* m_canvas = nullptr;
};

}
