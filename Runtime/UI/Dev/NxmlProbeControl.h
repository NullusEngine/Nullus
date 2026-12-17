#pragma once

#include "UI/Core/UIElement.h"

#include "Dev/NxmlProbeControl.generated.h"
#include "Reflection/Macros.h"

#include <string>
#include <utility>

namespace NLS::UI
{
    ENUM(NLS_UI_API NxmlProbeMode) { First, Second };

    // A tiny reflected control used to prove that a NXML tag can be discovered
    // and constructed from CLASS + ConstructElement alone. It is deliberately
    // absent from every hand-written control table.
    CLASS(NLS_UI_API NxmlProbeControl final) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new NxmlProbeControl(std::move(name), nodeGuid);
        }

        NxmlProbeControl(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty())
            : UIElement(UIElementType::Panel, std::move(name), nodeGuid)
        {
        }

        PROPERTY(DisplayName("Probe Text"), Getter(GetProbeText), Setter(SetProbeText))
        std::string m_probeText;

        [[nodiscard]] const std::string& GetProbeText() const { return m_probeText; }
        void SetProbeText(std::string value) { m_probeText = std::move(value); }

        [[nodiscard]] NxmlProbeMode GetProbeMode() const { return m_probeMode; }
        void SetProbeMode(NxmlProbeMode value) { m_probeMode = value; }

        PROPERTY(DisplayName("Mode"), Getter(GetProbeMode), Setter(SetProbeMode))
        NxmlProbeMode m_probeMode = NxmlProbeMode::First;
    };
}
