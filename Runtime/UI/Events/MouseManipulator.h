#pragma once

#include "UI/UIDef.h"
#include "UI/Events/EventBase.h"

namespace NLS::UI
{
    class UIElement;

    // Base for pointer-driven manipulators. A manipulator owns no element data; it registers callbacks on a target and
    // unregisters them when detached, so a control can change behaviour by replacing the manipulator.
    class NLS_UI_API MouseManipulator
    {
    public:
        MouseManipulator();
        virtual ~MouseManipulator();

        MouseManipulator(const MouseManipulator&) = delete;
        MouseManipulator& operator=(const MouseManipulator&) = delete;

        virtual void Attach(UIElement& element) = 0;
        virtual void Detach();

        [[nodiscard]] UIElement* GetTarget() const { return m_target; }
        [[nodiscard]] virtual bool CanStartManipulation(const PointerEventBase& event) const;

    protected:
        UIElement* m_target = nullptr;
    };
}
