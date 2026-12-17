#pragma once

#include "UI/UIDef.h"
#include "UI/Core/EntityId.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Rendering/UIRenderCommandList.h"

#include <functional>

namespace NLS::UI
{
    class VisualPanel;
    class UIRenderTreeManager;

    // Per-view host contract. Repaint updates the tree/layout/render data; Render submits the retained commands. A
    // concrete backend owns the Panel, so a GUIView never needs to know how a panel is stored.
    class NLS_UI_API IWindowBackend
    {
    public:
        virtual ~IWindowBackend() = default;

        [[nodiscard]] virtual EntityId GetEntityId() const = 0;
        // A backend that owns a tree exposes its panel; a backend that paints an existing Panel
        // may return null until its first repaint has created the content surface.
        [[nodiscard]] virtual VisualPanel* GetPanel() = 0;
        [[nodiscard]] virtual const UIDrawSnapshot& GetSnapshot() const = 0;
        // The retained command stream produced by Repaint. Hosts should render from this
        // rather than rebuilding a second tree from the snapshot.
        [[nodiscard]] virtual UIRenderTreeManager& GetRenderTree() = 0;

        // The viewport the GUIView wants painted. Repaint consumes this rather than
        // reaching back into the view, so a host with a native window can override it
        // with the native client metrics.
        virtual void SetViewport(float width, float height, float dpiScale, uint64_t frameId) = 0;
        virtual bool Repaint() = 0;
        // Rebuild the draw state from the current retained tree without rebuilding panel content.
        // Backends whose Repaint already uses an existing tree can keep the default implementation.
        virtual bool RepaintCurrentContent() { return Repaint(); }
        virtual void Render(const std::function<void(const UIRenderCommand&)>& visitor) = 0;
    };
}
