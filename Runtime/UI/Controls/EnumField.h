#pragma once

#include "UI/Controls/ControlResult.h"
#include "UI/Core/UIElement.h"

#include "Controls/EnumField.generated.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace NLS::UI
{
    class ButtonStripField;
    class Dropdown;

    // What an enum field is told to show. The host resolves its choices to labels and an
    // initial selection (or checked rows for a flags value); the element owns the rendering
    // -- a dropdown, or a strip of buttons when `useButtons` is set -- and reports changes.
    struct EnumFieldOptions
    {
        std::vector<std::string> items;
        int32_t selected = -1;
        std::vector<bool> checkedRows;
        bool multipleSelection = false;
        bool useButtons = false;
        bool mixed = false;
        std::string placeholder;
        ControlOptions control{};
    };

    // An enum/choice field: a dropdown, or a button strip for short enums, reporting either a
    // single new selection or individual flag toggles depending on the mode the host asked for.
    CLASS(NLS_UI_API EnumField, ElementType("EnumField")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new EnumField(std::move(name), nodeGuid);
        }

        explicit EnumField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~EnumField() override = default;

        EnumField(const EnumField&) = delete;
        EnumField& operator=(const EnumField&) = delete;

        void Synchronize(const EnumFieldOptions& options);
        [[nodiscard]] const EnumFieldOptions& GetOptions() const { return m_options; }

        // Single-selection changes (both renderings) and dropdown flag choices, which arrive
        // as selections of a host-precomputed toggled value.
        std::function<void(int32_t index)> OnSelectionChanged;
        // Button-strip flag toggles: the option index and its new checked state.
        std::function<void(int32_t index, bool checked)> OnItemToggled;

    protected:
        /**
         * @brief Allows an open dropdown to extend beyond the field while preserving ancestor clips.
         * @return Whether the field itself clips its children.
         */
        [[nodiscard]] bool ClipsChildren() const override;

    private:
        void ResolveChildren();
        void RebuildChild();
        void ApplySelection();

        EnumFieldOptions m_options{};
        Dropdown* m_dropdown = nullptr;
        ButtonStripField* m_strip = nullptr;
        bool m_syncing = false;
    };
}
