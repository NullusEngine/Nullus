#pragma once

#include "UI/Controls/ControlResult.h"
#include "UI/Controls/Dropdown.h"
#include "UI/Core/UIElement.h"

#include "Controls/TagLayerFields.generated.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace NLS::UI
{
    struct TagFieldOptions
    {
        std::vector<std::string> items;
        std::string value;
        bool mixed = false;
        ControlOptions control{};
    };

    // A dropdown over the project's tags. A current value that is not in the tag list still
    // shows (appended as a choice), because a scene can carry a tag the settings no longer list.
    CLASS(NLS_UI_API TagField final, ElementType("TagField")) : public Dropdown
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new TagField(std::move(name), nodeGuid); }
        explicit TagField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const TagFieldOptions& options);
        [[nodiscard]] const TagFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] const std::string& GetTagValue() const { return m_options.value; }
        void SetTagValue(std::string value);
        void ApplySelection();

        std::function<void(const std::string& value)> OnSelectionChanged;

    private:
        TagFieldOptions m_options{};
    };

    struct LayerFieldOptions
    {
        std::vector<std::string> items;
        int32_t value = -1;
        bool mixed = false;
        ControlOptions control{};
    };

    // A dropdown over the project's layer names, reporting the layer index.
    CLASS(NLS_UI_API LayerField final, ElementType("LayerField")) : public Dropdown
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new LayerField(std::move(name), nodeGuid); }
        explicit LayerField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const LayerFieldOptions& options);
        [[nodiscard]] const LayerFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] int32_t GetLayerValue() const { return m_options.value; }
        void SetLayerValue(int32_t value);
        void ApplySelection();

        std::function<void(int32_t value)> OnSelectionChanged;

    private:
        LayerFieldOptions m_options{};
    };

    struct LayerMaskFieldOptions
    {
        // Up to 32 names; missing or empty entries display as "Layer N".
        std::vector<std::string> layerNames;
        uint32_t mask = 0;
        bool mixed = false;
        ControlOptions control{};
    };

    // A layer-mask dropdown: "Nothing"/"Everything" shortcuts plus one checked row per layer.
    // Toggling a layer reports the new mask and the single changed bit (0 for the shortcuts),
    // which is the component mask a property commit carries.
    CLASS(NLS_UI_API LayerMaskField final, ElementType("LayerMaskField")) : public Dropdown
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new LayerMaskField(std::move(name), nodeGuid); }
        explicit LayerMaskField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const LayerMaskFieldOptions& options);
        [[nodiscard]] const LayerMaskFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] uint32_t GetLayerMaskValue() const { return m_options.mask; }
        void SetLayerMaskValue(uint32_t mask);
        void ApplySelection();

        std::function<void(uint32_t mask, uint32_t changedBit)> OnMaskChanged;

    private:
        LayerMaskFieldOptions m_options{};
    };
}
