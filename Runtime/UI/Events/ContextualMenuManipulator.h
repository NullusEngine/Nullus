#pragma once

#include "UI/UIDef.h"
#include "UI/Events/MouseManipulator.h"
#include "UI/Events/EventCallbackRegistry.h"

#include <functional>

namespace NLS::UI
{
    // Registers a right-click/context-menu callback on a target. The popup content itself belongs to the host's
    // contextual-menu service; this manipulator only recognizes the gesture and reports the anchor element.
    class NLS_UI_API ContextualMenuManipulator final : public MouseManipulator
    {
    public:
        using MenuBuilder = std::function<void(UIElement& anchor)>;

        ContextualMenuManipulator() = default;
        explicit ContextualMenuManipulator(MenuBuilder builder);
        ~ContextualMenuManipulator() override;

        void Attach(UIElement& element) override;
        void Detach() override;
        void SetMenuBuilder(MenuBuilder builder) { m_builder = std::move(builder); }

    private:
        MenuBuilder m_builder;
        UIEventCallbackHandle m_handle = 0u;
    };
}
