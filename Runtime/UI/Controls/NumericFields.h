#pragma once

#include "UI/Controls/ControlResult.h"
#include "UI/Controls/TextField.h"
#include "UI/Core/UIElement.h"

#include "Controls/NumericFields.generated.h"

#include <cstdint>
#include <functional>
#include <optional>

namespace NLS::UI
{
    // Options shared in shape by the six numeric leaf fields; each field's options carry the
    // value in the field's own numeric type so a 64-bit integer never round-trips through double.
    struct FloatFieldOptions
    {
        float value = 0.0f;
        std::optional<float> minimum;
        std::optional<float> maximum;
        bool mixed = false;
        bool delayed = false;
        ControlOptions control{};
    };

    struct IntegerFieldOptions
    {
        int32_t value = 0;
        std::optional<int32_t> minimum;
        std::optional<int32_t> maximum;
        bool mixed = false;
        bool delayed = false;
        ControlOptions control{};
    };

    struct DoubleFieldOptions
    {
        double value = 0.0;
        std::optional<double> minimum;
        std::optional<double> maximum;
        bool mixed = false;
        bool delayed = false;
        ControlOptions control{};
    };

    struct LongFieldOptions
    {
        int64_t value = 0;
        std::optional<int64_t> minimum;
        std::optional<int64_t> maximum;
        bool mixed = false;
        bool delayed = false;
        ControlOptions control{};
    };

    struct UnsignedIntegerFieldOptions
    {
        uint32_t value = 0;
        std::optional<uint32_t> minimum;
        std::optional<uint32_t> maximum;
        bool mixed = false;
        bool delayed = false;
        ControlOptions control{};
    };

    struct UnsignedLongFieldOptions
    {
        uint64_t value = 0;
        std::optional<uint64_t> minimum;
        std::optional<uint64_t> maximum;
        bool mixed = false;
        bool delayed = false;
        ControlOptions control{};
    };

    // A numeric text field in one exact numeric type: expressions evaluate through the shared
    // NumericExpression parser, the result clamps to the options' range, and a valid edit reports
    // through OnValueChanged while the text the user typed stays untouched until focus leaves,
    // when it reformats to the canonical spelling. Delayed fields commit on Enter/focus-loss only
    // (single-line text mode); continuous fields report every valid keystroke.
    CLASS(NLS_UI_API FloatField final, ElementType("FloatField")) : public TextField
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new FloatField(std::move(name), nodeGuid); }
        explicit FloatField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const FloatFieldOptions& options);
        [[nodiscard]] const FloatFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] float GetNumericValue() const { return m_options.value; }
        void SetNumericValue(float value);
        void CommitBuffer();

        std::function<void(float value)> OnValueChanged;

    protected:
        void OnDefaultAction(UIEvent& event) override;

    private:
        void SyncText();

        FloatFieldOptions m_options{};
        bool m_syncing = false;
    };

    CLASS(NLS_UI_API IntegerField final, ElementType("IntegerField")) : public TextField
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new IntegerField(std::move(name), nodeGuid); }
        explicit IntegerField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const IntegerFieldOptions& options);
        [[nodiscard]] const IntegerFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] int32_t GetNumericValue() const { return m_options.value; }
        void SetNumericValue(int32_t value);
        void CommitBuffer();

        std::function<void(int32_t value)> OnValueChanged;

    protected:
        void OnDefaultAction(UIEvent& event) override;

    private:
        void SyncText();

        IntegerFieldOptions m_options{};
        bool m_syncing = false;
    };

    CLASS(NLS_UI_API DoubleField final, ElementType("DoubleField")) : public TextField
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new DoubleField(std::move(name), nodeGuid); }
        explicit DoubleField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const DoubleFieldOptions& options);
        [[nodiscard]] const DoubleFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] double GetNumericValue() const { return m_options.value; }
        void SetNumericValue(double value);
        void CommitBuffer();

        std::function<void(double value)> OnValueChanged;

    protected:
        void OnDefaultAction(UIEvent& event) override;

    private:
        void SyncText();

        DoubleFieldOptions m_options{};
        bool m_syncing = false;
    };

    CLASS(NLS_UI_API LongField final, ElementType("LongField")) : public TextField
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new LongField(std::move(name), nodeGuid); }
        explicit LongField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const LongFieldOptions& options);
        [[nodiscard]] const LongFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] int64_t GetNumericValue() const { return m_options.value; }
        void SetNumericValue(int64_t value);
        void CommitBuffer();

        std::function<void(int64_t value)> OnValueChanged;

    protected:
        void OnDefaultAction(UIEvent& event) override;

    private:
        void SyncText();

        LongFieldOptions m_options{};
        bool m_syncing = false;
    };

    CLASS(NLS_UI_API UnsignedIntegerField final, ElementType("UnsignedIntegerField")) : public TextField
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new UnsignedIntegerField(std::move(name), nodeGuid); }
        explicit UnsignedIntegerField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const UnsignedIntegerFieldOptions& options);
        [[nodiscard]] const UnsignedIntegerFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] uint32_t GetNumericValue() const { return m_options.value; }
        void SetNumericValue(uint32_t value);
        void CommitBuffer();

        std::function<void(uint32_t value)> OnValueChanged;

    protected:
        void OnDefaultAction(UIEvent& event) override;

    private:
        void SyncText();

        UnsignedIntegerFieldOptions m_options{};
        bool m_syncing = false;
    };

    CLASS(NLS_UI_API UnsignedLongField final, ElementType("UnsignedLongField")) : public TextField
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new UnsignedLongField(std::move(name), nodeGuid); }
        explicit UnsignedLongField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const UnsignedLongFieldOptions& options);
        [[nodiscard]] const UnsignedLongFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] uint64_t GetNumericValue() const { return m_options.value; }
        void SetNumericValue(uint64_t value);
        void CommitBuffer();

        std::function<void(uint64_t value)> OnValueChanged;

    protected:
        void OnDefaultAction(UIEvent& event) override;

    private:
        void SyncText();

        UnsignedLongFieldOptions m_options{};
        bool m_syncing = false;
    };
}
