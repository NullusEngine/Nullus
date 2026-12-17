#pragma once

#include "UI/Core/UIElement.h"

#include "Controls/SelectionControls.generated.h"
#include "Reflection/Macros.h"

#include <functional>
#include <vector>

namespace NLS::UI
{
    class Toggle;
    class Button;
    class Label;

    // A set of mutually exclusive options. The host owns the option text;
    // the group owns which toggle is on and reports changes.
    CLASS(NLS_UI_API RadioButtonGroup final, ElementType("RadioButtonGroup")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new RadioButtonGroup(std::move(name), nodeGuid); }

        explicit RadioButtonGroup(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        uint32_t AddOption(std::string text);
        void SetSelected(uint32_t index);
        [[nodiscard]] uint32_t GetSelected() const { return m_selected; }
        [[nodiscard]] uint32_t GetOptionCount() const { return static_cast<uint32_t>(m_toggles.size()); }

        std::function<void(uint32_t index)> OnSelectionChanged;

    private:
        void SelectFromToggle(uint32_t index);
        std::vector<Toggle*> m_toggles;
        uint32_t m_selected = 0u;
        bool m_syncing = false;
    };

    // A row of buttons where exactly one is the current choice.
    CLASS(NLS_UI_API ButtonStripField final, ElementType("ButtonStripField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new ButtonStripField(std::move(name), nodeGuid); }

        explicit ButtonStripField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        uint32_t AddOption(std::string text);
        void SetSelected(uint32_t index);
        void SetMultipleSelection(bool enabled);
        void SetOptionSelected(uint32_t index, bool selected);
        [[nodiscard]] bool IsOptionSelected(uint32_t index) const;
        void ClearSelection();
        [[nodiscard]] uint32_t GetSelected() const { return m_selected; }
        [[nodiscard]] uint32_t GetOptionCount() const { return static_cast<uint32_t>(m_buttons.size()); }

        std::function<void(uint32_t index)> OnSelectionChanged;

    private:
        void SelectOption(uint32_t index);
        void SyncSelectedStyles();

        std::vector<Button*> m_buttons;
        std::vector<bool> m_optionSelected;
        uint32_t m_selected = 0u;
        bool m_multipleSelection = false;
    };
}
