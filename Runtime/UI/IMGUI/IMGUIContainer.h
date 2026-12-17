#pragma once

#include "UI/UIDef.h"
#include "UI/Core/UIElement.h"
#include "IMGUI/Event.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <functional>
#include <string>

namespace NLS::IMGUI
{
    // IMGUIContainer bridge: a retained element whose content is one IMGUI callback. The callback receives a
    // mutable snapshot because the Nullus paint path is snapshot-based; inside it the ported GUI/GUILayout controls
    // write into that snapshot exactly as GUIStyle.Draw writes into the current draw list.
    //
    // OnPaint first runs a Layout callback pass (so GUILayout has rects) and then the Repaint pass. That is a first
    // bridge step; once GUIView dispatches a real Layout event, the host can run the callback for that event instead.
    class NLS_UI_API IMGUIContainer final : public NLS::UI::UIElement
    {
    public:
        using OnGUI = std::function<void(NLS::UI::UIDrawSnapshot&)>;

        explicit IMGUIContainer(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~IMGUIContainer() override = default;

        void SetOnGUI(OnGUI callback);
        [[nodiscard]] const OnGUI& GetOnGUI() const { return m_onGUI; }

        [[nodiscard]] bool ShouldTakeFocus() const override { return true; }

    protected:
        void OnPaint(NLS::UI::UiPaintContext& context) const override;
        void OnDefaultAction(NLS::UI::UIEvent& event) override;

    private:
        bool RunGUI(EventType eventType, NLS::UI::UIDrawSnapshot& snapshot) const;

        OnGUI m_onGUI;
        uint32_t m_instanceId = 0u;
        NLS::Maths::Vector2 m_mousePosition{};
        uint32_t m_lastKeyCode = 0u;
        uint32_t m_lastCharacter = 0u;
        uint32_t m_lastModifiers = 0u;
        float m_lastWheel = 0.0f;
        std::string m_lastText;
        mutable NLS::UI::UIDrawSnapshot m_eventScratch;
    };
}
