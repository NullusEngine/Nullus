#pragma once

#include "UI/Controls/ControlResult.h"
#include "UI/Core/UIElement.h"

#include "Controls/ColorField.generated.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>

namespace NLS::UI
{
    class Button;
    class PropertyField;
    class TextField;
    class UIElement;

    // What a colour field is told to show. Channel edits clamp to [0, 1] unless `hdr` allows
    // values past it (the alpha channel always clamps)
    // treat their components.
    struct ColorFieldOptions
    {
        NLS::Maths::Color color{ 1.0f, 1.0f, 1.0f, 1.0f };
        bool showAlpha = true;
        bool hdr = false;
        bool mixed = false;
        bool pickerEnabled = false;
        std::string accessibleName;
        ControlOptions control{};
    };

    // A colour field: a preview swatch (which asks the host to open its picker) beside one
    // numeric channel field per component. Channel edits report the whole colour plus the
    // channel that changed, so a host can keep per-component undo granularity.
    CLASS(NLS_UI_API ColorField final, ElementType("ColorField")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new ColorField(std::move(name), nodeGuid);
        }

        explicit ColorField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~ColorField() override = default;

        ColorField(const ColorField&) = delete;
        ColorField& operator=(const ColorField&) = delete;

        void Synchronize(const ColorFieldOptions& options);
        [[nodiscard]] const ColorFieldOptions& GetOptions() const { return m_options; }

        std::function<void(const NLS::Maths::Color& color, int32_t channel)> OnColorChanged;
        std::function<void(const NLS::Maths::Vector2& position)> OnOpenPicker;

    private:
        void RebuildChildren();
        void UpdateSample() const;
        void SyncChannelTexts();

        ColorFieldOptions m_options{};
        Button* m_swatch = nullptr;
        UIElement* m_sample = nullptr;
        UIElement* m_alphaBar = nullptr;
        std::array<PropertyField*, 4> m_channelFields{};
        std::array<TextField*, 4> m_channelEditors{};
        bool m_syncing = false;
    };
}
