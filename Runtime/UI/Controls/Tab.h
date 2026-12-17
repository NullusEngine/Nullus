#pragma once

#include "UI/Controls/Button.h"

#include "Controls/Tab.generated.h"
#include "Reflection/Macros.h"

#include <functional>

namespace NLS::UI
{
    // A tab header button. Selection state is a class so NSS can style it;
    // TabView owns which tab is current.
    CLASS(NLS_UI_API Tab final, ElementType("Tab")) : public Button
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new Tab(std::move(name), nodeGuid);
        }

        explicit Tab(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~Tab() override = default;

        void SetSelected(bool selected);
        [[nodiscard]] bool IsSelected() const { return m_selected; }
        void SetCloseable(bool closeable);
        [[nodiscard]] bool IsCloseable() const { return m_closeable; }
        std::function<void(Tab&)> OnClose;

    private:
        bool m_selected = false;
        bool m_closeable = false;
        UIElement* m_closeButton = nullptr;
    };
}
