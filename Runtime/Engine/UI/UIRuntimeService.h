#pragma once

#include "UI/Events/UIInputRouter.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "EngineDef.h"

#include <cstdint>
#include <memory>
#include <vector>
#include <array>
#include <optional>

namespace NLS::UI
{
class TextField;
}

namespace NLS::Engine
{
    class UICanvasComponent;
}

namespace NLS::Engine
{
    // The shared UI core moved to NLS::UI::Core when the UI tree was relocated
    // into Runtime/UI/Core. This translation unit lives in NLS::Engine::UI, so
    // every core type has to be named in full here; an unqualified Vector2
    // does not resolve across the namespace boundary.
    using NLS::UI::InputEventQueue;
    using NLS::Maths::Rect;
    using NLS::UI::UIInputEvent;
    using NLS::Maths::Vector2;

    enum class UIWorldSnapshotPath : uint8_t
    {
        Direct,
        RenderTarget
    };

    struct NLS_ENGINE_API UIWorldDrawSnapshot
    {
        std::shared_ptr<const NLS::UI::UIDrawSnapshot> snapshot;
        int32_t sortOrder = 0;
        UIWorldSnapshotPath path = UIWorldSnapshotPath::Direct;
        bool depthTest = true;
        bool depthWrite = false;
        bool alwaysOnTop = false;
        Vector2 worldSize { 1.0f, 1.0f };
        float pixelsPerUnit = 100.0f;
    };

    class NLS_ENGINE_API UIRuntimeService final
    {
    public:
        void RegisterCanvas(UICanvasComponent& canvas);
        void UnregisterCanvas(UICanvasComponent& canvas);
        void SyncCanvases(const std::vector<UICanvasComponent*>& canvases);

        void Tick(float deltaSeconds, Vector2 viewportSize, float dpiScale, uint64_t frameId);
        bool DispatchInput(const UIInputEvent& event);
        uint32_t DispatchInputQueue(InputEventQueue& queue);
        void CancelInput(bool clearFocus = true);
        bool WantsKeyboardInput() const;
        bool WantsPointerInput() const;
        /** @brief Checks captured fields on the current input display.
         * @return Whether a canvas requests continuous pointer movement.
         */
        [[nodiscard]] bool WantsPointerWrap() const;
        std::optional<Rect> GetTextInputRect() const;
        uint64_t GetTextInputOwnerToken() const;
        void SetInputDisplay(uint32_t display);
        void ConfigureOutput(uint32_t display,Vector2 size,float dpi);
        [[nodiscard]] std::shared_ptr<const NLS::UI::UIDrawSnapshot> BuildScreenSnapshot(
            uint32_t viewportWidth,
            uint32_t viewportHeight,
            float dpiScale,
            uint64_t frameId,uint32_t display=0) const;
        [[nodiscard]] std::vector<UIWorldDrawSnapshot> BuildWorldSnapshots(
            uint32_t viewportWidth,
            uint32_t viewportHeight,
            float dpiScale,
            uint64_t frameId) const;
        [[nodiscard]] std::shared_ptr<const NLS::UI::UIDrawSnapshot> GetLatestSnapshot() const
        {
            return m_latestSnapshot;
        }
        [[nodiscard]] const std::vector<UICanvasComponent*>& GetCanvases() const { return m_canvases; }

    private:
        /** @brief Finds the text input target on the active display.
         * @return The focused field, or null when no field has focus.
         */
        [[nodiscard]] const NLS::UI::TextField* GetFocusedTextField() const;

        std::vector<UICanvasComponent*> m_canvases;
        std::shared_ptr<const NLS::UI::UIDrawSnapshot> m_latestSnapshot;
        struct Output { Vector2 size{};float dpi=1;bool configured=false; };
        std::array<Output,8> m_outputs{};
        uint32_t m_inputDisplay=0;
    };
}
