#pragma once

#include "UI/Controls/TextField.h"
#include "UI/Controls/TextField.h"
#include "UI/Core/UIElement.h"

#include "Controls/ValueFields.generated.h"
#include "Reflection/Macros.h"

#include "Math/Rect.h"
#include "Math/RectInt.h"
#include "Math/Vector2.h"
#include "Math/Vector2Int.h"
#include "Math/Vector3.h"
#include "Math/Vector3Int.h"
#include "Math/Vector4.h"

#include <array>
#include <functional>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace NLS::UI
{
    struct UIBounds
    {
        NLS::Maths::Vector3 center{ 0.0f, 0.0f, 0.0f };
        NLS::Maths::Vector3 extents{ 0.0f, 0.0f, 0.0f };
    };

    struct UIBoundsInt
    {
        std::array<int32_t, 3> center { 0, 0, 0 };
        std::array<int32_t, 3> extents { 0, 0, 0 };
    };

    CLASS(NLS_UI_API QuaternionEulerField final, ElementType("QuaternionEulerField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new QuaternionEulerField(std::move(name), nodeGuid); }
        explicit QuaternionEulerField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void SetQuaternionValue(NLS::Maths::Vector4 value);
        [[nodiscard]] NLS::Maths::Vector4 GetQuaternionValue() const { return m_value; }
    private:
        void SyncFromFields();
        NLS::Maths::Vector4 m_value { 0.0f, 0.0f, 0.0f, 1.0f };
        TextField* m_fields[4] = {};
        bool m_syncing = false;
    };

    CLASS(NLS_UI_API BoundsField final, ElementType("BoundsField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new BoundsField(std::move(name), nodeGuid); }
        explicit BoundsField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void SetBoundsValue(UIBounds value);
        [[nodiscard]] UIBounds GetBoundsValue() const { return m_value; }
    private:
        void SyncFromFields();
        UIBounds m_value {};
        TextField* m_fields[6] = {};
        bool m_syncing = false;
    };

    CLASS(NLS_UI_API BoundsIntField final, ElementType("BoundsIntField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new BoundsIntField(std::move(name), nodeGuid); }
        explicit BoundsIntField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void SetBoundsIntValue(UIBoundsInt value);
        [[nodiscard]] UIBoundsInt GetBoundsIntValue() const { return m_value; }
    private:
        void SyncFromFields();
        UIBoundsInt m_value {};
        TextField* m_fields[6] = {};
        bool m_syncing = false;
    };

    struct Vector2FieldOptions
    {
        NLS::Maths::Vector2 value{};
        std::optional<float> minimum;
        std::optional<float> maximum;
        bool mixed = false;
        ControlOptions control{};
    };

    struct Vector3FieldOptions
    {
        NLS::Maths::Vector3 value{};
        std::optional<float> minimum;
        std::optional<float> maximum;
        bool mixed = false;
        ControlOptions control{};
    };

    struct Vector4FieldOptions
    {
        NLS::Maths::Vector4 value{};
        std::optional<float> minimum;
        std::optional<float> maximum;
        bool mixed = false;
        ControlOptions control{};
    };

    struct Vector2IntFieldOptions
    {
        NLS::Maths::Vector2Int value{};
        std::optional<int32_t> minimum;
        std::optional<int32_t> maximum;
        bool mixed = false;
        ControlOptions control{};
    };

    struct Vector3IntFieldOptions
    {
        NLS::Maths::Vector3Int value{};
        std::optional<int32_t> minimum;
        std::optional<int32_t> maximum;
        bool mixed = false;
        ControlOptions control{};
    };

    struct RectFieldOptions
    {
        NLS::Maths::Rect value{};
        std::optional<float> minimum;
        std::optional<float> maximum;
        bool mixed = false;
        ControlOptions control{};
    };

    struct RectIntFieldOptions
    {
        NLS::Maths::RectInt value{};
        std::optional<int32_t> minimum;
        std::optional<int32_t> maximum;
        bool mixed = false;
        ControlOptions control{};
    };

    // One numeric editor per component, labelled like the Inspector's vector rows. An edit to one
    // component reports the whole value plus the component index, so a host commits with the same
    // component mask it used for its hand-built rows.
    CLASS(NLS_UI_API Vector2Field final, ElementType("Vector2Field")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new Vector2Field(std::move(name), nodeGuid); }
        explicit Vector2Field(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void Synchronize(const Vector2FieldOptions& options);
        [[nodiscard]] const Vector2FieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] NLS::Maths::Vector2 GetVectorValue() const { return m_options.value; }
        void SetValue(NLS::Maths::Vector2 value);
        void ApplyAxisEdit(int32_t component, std::string_view text);
        std::function<void(const NLS::Maths::Vector2& value, int32_t component)> OnValueChanged;
    private:
        void ResolveEditors();
        Vector2FieldOptions m_options{};
        std::array<TextField*, 2> m_editors{};
        bool m_syncing = false;
    };

    CLASS(NLS_UI_API Vector3Field final, ElementType("Vector3Field")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new Vector3Field(std::move(name), nodeGuid); }
        explicit Vector3Field(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void Synchronize(const Vector3FieldOptions& options);
        [[nodiscard]] const Vector3FieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] NLS::Maths::Vector3 GetVectorValue() const { return m_options.value; }
        void SetValue(NLS::Maths::Vector3 value);
        void ApplyAxisEdit(int32_t component, std::string_view text);
        std::function<void(const NLS::Maths::Vector3& value, int32_t component)> OnValueChanged;
    private:
        void ResolveEditors();
        Vector3FieldOptions m_options{};
        std::array<TextField*, 3> m_editors{};
        bool m_syncing = false;
    };

    CLASS(NLS_UI_API Vector4Field final, ElementType("Vector4Field")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new Vector4Field(std::move(name), nodeGuid); }
        explicit Vector4Field(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void Synchronize(const Vector4FieldOptions& options);
        [[nodiscard]] const Vector4FieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] NLS::Maths::Vector4 GetVectorValue() const { return m_options.value; }
        void SetValue(NLS::Maths::Vector4 value);
        void ApplyAxisEdit(int32_t component, std::string_view text);
        std::function<void(const NLS::Maths::Vector4& value, int32_t component)> OnValueChanged;
    private:
        void ResolveEditors();
        Vector4FieldOptions m_options{};
        std::array<TextField*, 4> m_editors{};
        bool m_syncing = false;
    };

    CLASS(NLS_UI_API Vector2IntField final, ElementType("Vector2IntField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new Vector2IntField(std::move(name), nodeGuid); }
        explicit Vector2IntField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void Synchronize(const Vector2IntFieldOptions& options);
        [[nodiscard]] const Vector2IntFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] NLS::Maths::Vector2Int GetVectorValue() const { return m_options.value; }
        void SetValue(NLS::Maths::Vector2Int value);
        void ApplyAxisEdit(int32_t component, std::string_view text);
        std::function<void(const NLS::Maths::Vector2Int& value, int32_t component)> OnValueChanged;
    private:
        void ResolveEditors();
        Vector2IntFieldOptions m_options{};
        std::array<TextField*, 2> m_editors{};
        bool m_syncing = false;
    };

    CLASS(NLS_UI_API Vector3IntField final, ElementType("Vector3IntField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new Vector3IntField(std::move(name), nodeGuid); }
        explicit Vector3IntField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void Synchronize(const Vector3IntFieldOptions& options);
        [[nodiscard]] const Vector3IntFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] NLS::Maths::Vector3Int GetVectorValue() const { return m_options.value; }
        void SetValue(NLS::Maths::Vector3Int value);
        void ApplyAxisEdit(int32_t component, std::string_view text);
        std::function<void(const NLS::Maths::Vector3Int& value, int32_t component)> OnValueChanged;
    private:
        void ResolveEditors();
        Vector3IntFieldOptions m_options{};
        std::array<TextField*, 3> m_editors{};
        bool m_syncing = false;
    };

    CLASS(NLS_UI_API RectField final, ElementType("RectField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new RectField(std::move(name), nodeGuid); }
        explicit RectField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void Synchronize(const RectFieldOptions& options);
        [[nodiscard]] const RectFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] NLS::Maths::Rect GetVectorValue() const { return m_options.value; }
        void SetValue(NLS::Maths::Rect value);
        void ApplyAxisEdit(int32_t component, std::string_view text);
        std::function<void(const NLS::Maths::Rect& value, int32_t component)> OnValueChanged;
    private:
        void ResolveEditors();
        RectFieldOptions m_options{};
        std::array<TextField*, 4> m_editors{};
        bool m_syncing = false;
    };

    CLASS(NLS_UI_API RectIntField final, ElementType("RectIntField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new RectIntField(std::move(name), nodeGuid); }
        explicit RectIntField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void Synchronize(const RectIntFieldOptions& options);
        [[nodiscard]] const RectIntFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] NLS::Maths::RectInt GetVectorValue() const { return m_options.value; }
        void SetValue(NLS::Maths::RectInt value);
        void ApplyAxisEdit(int32_t component, std::string_view text);
        std::function<void(const NLS::Maths::RectInt& value, int32_t component)> OnValueChanged;
    private:
        void ResolveEditors();
        RectIntFieldOptions m_options{};
        std::array<TextField*, 4> m_editors{};
        bool m_syncing = false;
    };

    CLASS(NLS_UI_API MaskField final, ElementType("MaskField")) : public TextField
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new MaskField(std::move(name), nodeGuid); }
        explicit MaskField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void SetMaskValue(int32_t value);
        [[nodiscard]] int32_t GetMaskValue() const { return m_mask; }
        void SetMixed(bool mixed);
        void SetOptions(std::vector<std::string> options);
        [[nodiscard]] const std::vector<std::string>& GetOptions() const { return m_options; }
        void SetOnMaskChanged(std::function<void(uint32_t bitIndex, bool enabled)> callback)
        { m_onMaskChanged = std::move(callback); }
        void SetMenuOpen(bool open);
        void OnDefaultAction(UIEvent& event) override;
    private:
        void RefreshDisplay();
        std::vector<std::string> m_options;
        std::function<void(uint32_t, bool)> m_onMaskChanged;
        UIElement* m_menu = nullptr;
        int32_t m_mask = 0;
        bool m_mixed = false;
        bool m_menuOpen = false;
    };

    CLASS(NLS_UI_API Mask64Field final, ElementType("Mask64Field")) : public TextField
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new Mask64Field(std::move(name), nodeGuid); }
        explicit Mask64Field(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        void SetMask64Value(uint64_t value);
        [[nodiscard]] uint64_t GetMask64Value() const { return m_mask; }
        void SetOptions(std::vector<std::string> options);
        [[nodiscard]] const std::vector<std::string>& GetOptions() const { return m_options; }
        void SetMenuOpen(bool open);
        void OnDefaultAction(UIEvent& event) override;
    private:
        void RefreshDisplay();
        std::vector<std::string> m_options;
        UIElement* m_menu = nullptr;
        uint64_t m_mask = 0u;
    };
}
