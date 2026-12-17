#pragma once

#include "UI/UIDef.h"

#include <Math/Rect.h>

#include <functional>
#include <utility>

namespace NLS::UI
{
    // Platform candidate-window placement. The UI only knows the caret rectangle; a host-backed implementation moves
    // the native IME candidate window.
    class UIImeBridge
    {
    public:
        virtual ~UIImeBridge() = default;
        virtual void SetCandidateRect(const NLS::Maths::Rect& clientRect) = 0;
        virtual void Hide() = 0;
    };

    class NLS_UI_API UIFunctionalImeBridge final : public UIImeBridge
    {
    public:
        using Placement = std::function<void(const NLS::Maths::Rect&)>;
        using Hider = std::function<void()>;

        UIFunctionalImeBridge(Placement placement, Hider hider)
            : m_placement(std::move(placement))
            , m_hider(std::move(hider))
        {
        }

        void SetCandidateRect(const NLS::Maths::Rect& clientRect) override
        {
            if (m_placement)
                m_placement(clientRect);
        }

        void Hide() override
        {
            if (m_hider)
                m_hider();
        }

    private:
        Placement m_placement;
        Hider m_hider;
    };

    class NLS_UI_API UIImeBridgeSystem final
    {
    public:
        static void Set(UIImeBridge* bridge);
        [[nodiscard]] static UIImeBridge* Get();
    };
}
