#pragma once

#include "UI/Controls/ControlResult.h"
#include "UI/Controls/EnumField.h"
#include "UI/Controls/NumericFields.h"
#include "UI/Controls/ValueFields.h"
#include "UI/Core/UIElement.h"

#include "Controls/StyleFields.generated.h"

#include "Math/Vector2.h"
#include "Math/Vector3.h"

#include <cstdint>
#include <functional>

namespace NLS::UI
{
    class Dropdown;
    class FloatField;

    struct AngleFieldOptions
    {
        float degrees = 0.0f;
        bool mixed = false;
        ControlOptions control{};
    };

    // An angle editor: a numeric field whose unit dropdown (degrees/radians/gradians/turns)
    // converts the display value; the stored and reported value is always degrees.
    CLASS(NLS_UI_API AngleField final, ElementType("AngleField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new AngleField(std::move(name), nodeGuid); }
        explicit AngleField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const AngleFieldOptions& options);
        [[nodiscard]] const AngleFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] float GetDegrees() const { return m_options.degrees; }
        [[nodiscard]] int32_t GetUnit() const { return m_unit; }
        void ApplyValueEdit();
        void ApplyUnitEdit();

        std::function<void(float degrees)> OnValueChanged;

    private:
        void ResolveChildren();
        void RefreshDisplay();

        AngleFieldOptions m_options{};
        int32_t m_unit = 0;
        FloatField* m_valueField = nullptr;
        Dropdown* m_unitDropdown = nullptr;
        bool m_syncing = false;
    };

    struct LengthValue
    {
        float value = 0.0f;
        bool percent = false;
    };

    struct LengthFieldOptions
    {
        LengthValue value;
        bool mixed = false;
        ControlOptions control{};
    };

    // A length editor: a numeric field plus a px/% unit dropdown. The two forms are stored
    // apart because a percentage is not a pixel count at any zoom.
    CLASS(NLS_UI_API LengthField final, ElementType("LengthField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new LengthField(std::move(name), nodeGuid); }
        explicit LengthField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const LengthFieldOptions& options);
        [[nodiscard]] const LengthFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] const LengthValue& GetLengthValue() const { return m_options.value; }
        void ApplyValueEdit();
        void ApplyUnitEdit();

        std::function<void(const LengthValue& value)> OnValueChanged;

    private:
        void ResolveChildren();

        LengthFieldOptions m_options{};
        FloatField* m_valueField = nullptr;
        Dropdown* m_unitDropdown = nullptr;
        bool m_syncing = false;
    };

    struct TimeValueFieldOptions
    {
        float seconds = 0.0f;
        bool mixed = false;
        ControlOptions control{};
    };

    // A time span editor: seconds stored, seconds or milliseconds displayed.
    CLASS(NLS_UI_API TimeValueField final, ElementType("TimeValueField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new TimeValueField(std::move(name), nodeGuid); }
        explicit TimeValueField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const TimeValueFieldOptions& options);
        [[nodiscard]] const TimeValueFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] float GetSeconds() const { return m_options.seconds; }
        void ApplyValueEdit();
        void ApplyUnitEdit();

        std::function<void(float seconds)> OnValueChanged;

    private:
        void ResolveChildren();
        void RefreshDisplay();

        TimeValueFieldOptions m_options{};
        int32_t m_unit = 0;
        FloatField* m_valueField = nullptr;
        Dropdown* m_unitDropdown = nullptr;
        bool m_syncing = false;
    };

    // An enum field presented as a button strip: EnumField with the strip forced on, the
    // presentation EnumToggleField uses for style enums.
    CLASS(NLS_UI_API EnumToggleField final, ElementType("EnumToggleField")) : public EnumField
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new EnumToggleField(std::move(name), nodeGuid); }
        explicit EnumToggleField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~EnumToggleField() override = default;

        EnumToggleField(const EnumToggleField&) = delete;
        EnumToggleField& operator=(const EnumToggleField&) = delete;

        using EnumField::Synchronize;
        void Synchronize(const EnumFieldOptions& options);
    };

    struct ScaleFieldOptions
    {
        NLS::Maths::Vector3 value{ 1.0f, 1.0f, 1.0f };
        bool mixed = false;
        ControlOptions control{};
    };

    // A scale triple: a Vector3Field child presented as scale. Kept a distinct type so a
    // document or host can tell position from scale slots apart.
    CLASS(NLS_UI_API ScaleField final, ElementType("ScaleField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new ScaleField(std::move(name), nodeGuid); }
        explicit ScaleField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const ScaleFieldOptions& options);
        [[nodiscard]] const ScaleFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] const NLS::Maths::Vector3& GetScaleValue() const { return m_options.value; }
        void ApplyChildEdit();

        std::function<void(const NLS::Maths::Vector3& value)> OnValueChanged;

    private:
        void ResolveChild();

        ScaleFieldOptions m_options{};
        Vector3Field* m_valueField = nullptr;
    };

    struct RotateFieldOptions
    {
        NLS::Maths::Vector3 value{};
        bool mixed = false;
        ControlOptions control{};
    };

    // An Euler rotation triple: a Vector3Field child presented as rotation angles.
    CLASS(NLS_UI_API RotateField final, ElementType("RotateField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new RotateField(std::move(name), nodeGuid); }
        explicit RotateField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const RotateFieldOptions& options);
        [[nodiscard]] const RotateFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] const NLS::Maths::Vector3& GetRotateValue() const { return m_options.value; }
        void ApplyChildEdit();

        std::function<void(const NLS::Maths::Vector3& value)> OnValueChanged;

    private:
        void ResolveChild();

        RotateFieldOptions m_options{};
        Vector3Field* m_valueField = nullptr;
    };

    struct TranslateFieldOptions
    {
        LengthValue x;
        LengthValue y;
        bool mixed = false;
        ControlOptions control{};
    };

    // A translation pair: two LengthField children (x and y).
    CLASS(NLS_UI_API TranslateField final, ElementType("TranslateField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new TranslateField(std::move(name), nodeGuid); }
        explicit TranslateField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const TranslateFieldOptions& options);
        [[nodiscard]] const TranslateFieldOptions& GetOptions() const { return m_options; }
        void ApplyChildEdit();

        std::function<void(const LengthValue& x, const LengthValue& y)> OnValueChanged;

    private:
        void ResolveChildren();

        TranslateFieldOptions m_options{};
        LengthField* m_xField = nullptr;
        LengthField* m_yField = nullptr;
    };
}
