#pragma once

#include "UI/UIDef.h"
#include "UI/Events/EventBase.h"
#include "UI/Events/EventCallbackRegistry.h"

namespace NLS::UI
{
    class UIElement;

    // Base for keyboard-driven manipulators. Mirrors MouseManipulator but targets
    // key events: a control installs one, receives OnKeyDown/OnKeyUp while focused,
    // and removes itself through Detach.
    class NLS_UI_API KeyboardManipulator
    {
    public:
        KeyboardManipulator();
        virtual ~KeyboardManipulator();

        KeyboardManipulator(const KeyboardManipulator&) = delete;
        KeyboardManipulator& operator=(const KeyboardManipulator&) = delete;

        virtual void Attach(UIElement& element) = 0;
        virtual void Detach();

        [[nodiscard]] UIElement* GetTarget() const { return m_target; }
        [[nodiscard]] virtual bool ShouldProcessKey(const KeyboardEventBase& event) const;

    protected:
        // Registers the key callbacks. A derived Attach calls this after storing its
        // own state so the base can keep the target and handles in one place.
        void AttachHandlers(UIElement& element);
        virtual void OnKeyDown(KeyboardEventBase& event);
        virtual void OnKeyUp(KeyboardEventBase& event);

        UIElement* m_target = nullptr;

    private:
        std::vector<UIEventCallbackHandle> m_handles;
    };
}
