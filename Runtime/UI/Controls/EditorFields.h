#pragma once

#include "UI/Controls/ControlResult.h"
#include "UI/Controls/Dropdown.h"
#include "UI/Controls/NumericFields.h"
#include "UI/Core/UIElement.h"

#include "Controls/EditorFields.generated.h"

#include "Math/Color.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace NLS::UI
{
    class Toggle;

    struct CursorFieldOptions
    {
        // Empty shows the built-in cursor names.
        std::vector<std::string> items;
        int32_t value = 0;
        bool mixed = false;
        ControlOptions control{};
    };

    // A dropdown over cursor kinds, reporting the chosen UICursor index.
    CLASS(NLS_UI_API CursorField final, ElementType("CursorField")) : public Dropdown
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new CursorField(std::move(name), nodeGuid); }
        explicit CursorField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const CursorFieldOptions& options);
        [[nodiscard]] const CursorFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] int32_t GetCursorValue() const { return m_options.value; }
        void SetCursorValue(int32_t value);
        void ApplySelection();

        std::function<void(int32_t value)> OnSelectionChanged;

    private:
        CursorFieldOptions m_options{};
    };

    struct FontFieldOptions
    {
        std::vector<std::string> items;
        std::string value;
        bool mixed = false;
        ControlOptions control{};
    };

    // A dropdown over font asset ids/names, reporting the chosen font id.
    CLASS(NLS_UI_API FontField final, ElementType("FontField")) : public Dropdown
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new FontField(std::move(name), nodeGuid); }
        explicit FontField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const FontFieldOptions& options);
        [[nodiscard]] const FontFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] const std::string& GetFontValue() const { return m_options.value; }
        void SetFontValue(std::string value);
        void ApplySelection();

        std::function<void(const std::string& value)> OnSelectionChanged;

    private:
        FontFieldOptions m_options{};
    };

    struct LoadableSceneIdFieldOptions
    {
        std::vector<std::string> items;
        int32_t selectedIndex = 0;
        bool mixed = false;
        ControlOptions control{};
    };

    // A dropdown over loadable scenes, reporting the chosen index; the host owns the
    // index-to-id mapping, exactly as its picker entries do.
    CLASS(NLS_UI_API LoadableSceneIdField final, ElementType("LoadableSceneIdField")) : public Dropdown
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new LoadableSceneIdField(std::move(name), nodeGuid); }
        explicit LoadableSceneIdField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const LoadableSceneIdFieldOptions& options);
        [[nodiscard]] const LoadableSceneIdFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] int32_t GetSelectedIndex() const { return m_options.selectedIndex; }
        void SetSelectedIndex(int32_t index);
        void ApplySelection();

        std::function<void(int32_t index)> OnSelectionChanged;

    private:
        LoadableSceneIdFieldOptions m_options{};
    };

    struct LoadableObjectIdFieldOptions
    {
        std::vector<std::string> items;
        int32_t selectedIndex = 0;
        bool mixed = false;
        ControlOptions control{};
    };

    // A dropdown over loadable objects, reporting the chosen index (host owns the mapping).
    CLASS(NLS_UI_API LoadableObjectIdField final, ElementType("LoadableObjectIdField")) : public Dropdown
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new LoadableObjectIdField(std::move(name), nodeGuid); }
        explicit LoadableObjectIdField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const LoadableObjectIdFieldOptions& options);
        [[nodiscard]] const LoadableObjectIdFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] int32_t GetSelectedIndex() const { return m_options.selectedIndex; }
        void SetSelectedIndex(int32_t index);
        void ApplySelection();

        std::function<void(int32_t index)> OnSelectionChanged;

    private:
        LoadableObjectIdFieldOptions m_options{};
    };

    struct FontDefinitionValue
    {
        std::string font;
        float size = 12.0f;
    };

    struct FontDefinitionFieldOptions
    {
        std::vector<std::string> fonts;
        FontDefinitionValue value;
        bool mixed = false;
        ControlOptions control{};
    };

    // A font dropdown plus a size field: FontDefinition editor in one row.
    CLASS(NLS_UI_API FontDefinitionField final, ElementType("FontDefinitionField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new FontDefinitionField(std::move(name), nodeGuid); }
        explicit FontDefinitionField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const FontDefinitionFieldOptions& options);
        [[nodiscard]] const FontDefinitionFieldOptions& GetOptions() const { return m_options; }
        [[nodiscard]] const FontDefinitionValue& GetValue() const { return m_options.value; }
        void ApplyFontEdit();
        void ApplySizeEdit();

        std::function<void(const FontDefinitionValue& value)> OnValueChanged;

    private:
        void ResolveChildren();

        FontDefinitionFieldOptions m_options{};
        FontField* m_font = nullptr;
        FloatField* m_size = nullptr;
    };

    struct RatioFieldOptions
    {
        int32_t width = 0;
        int32_t height = 0;
        bool locked = false;
        bool mixed = false;
        ControlOptions control{};
    };

    // Width and height integer fields with a lock toggle: while locked, editing one side
    // rescales the other by the ratio the pair had when the edit started.
    CLASS(NLS_UI_API RatioField final, ElementType("RatioField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new RatioField(std::move(name), nodeGuid); }
        explicit RatioField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const RatioFieldOptions& options);
        [[nodiscard]] const RatioFieldOptions& GetOptions() const { return m_options; }
        void ApplyWidthEdit();
        void ApplyHeightEdit();
        void ApplyLockEdit();

        std::function<void(int32_t width, int32_t height, bool locked)> OnValueChanged;

    private:
        void ResolveChildren();

        RatioFieldOptions m_options{};
        IntegerField* m_widthField = nullptr;
        IntegerField* m_heightField = nullptr;
        Toggle* m_lockToggle = nullptr;
    };

    struct AnimationIterationCountFieldOptions
    {
        int32_t iterations = 1;
        bool infinite = false;
        bool mixed = false;
        ControlOptions control{};
    };

    // An iteration count: a finite count field, or the infinite toggle beside it (which
    // disables the count). AnimationIterationCount editor.
    CLASS(NLS_UI_API AnimationIterationCountField final, ElementType("AnimationIterationCountField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new AnimationIterationCountField(std::move(name), nodeGuid); }
        explicit AnimationIterationCountField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const AnimationIterationCountFieldOptions& options);
        [[nodiscard]] const AnimationIterationCountFieldOptions& GetOptions() const { return m_options; }
        void ApplyCountEdit();
        void ApplyInfiniteEdit();

        std::function<void(int32_t iterations, bool infinite)> OnValueChanged;

    private:
        void ResolveChildren();

        AnimationIterationCountFieldOptions m_options{};
        IntegerField* m_countField = nullptr;
        Toggle* m_infiniteToggle = nullptr;
    };

    struct BackgroundFieldOptions
    {
        // 0 = None, 1 = Color, 2 = Texture.
        int32_t mode = 0;
        NLS::Maths::Color color{ 1.0f, 1.0f, 1.0f, 1.0f };
        std::string textureId;
        bool mixed = false;
        ControlOptions control{};
    };

    // A background preview with a mode dropdown. The preview reports activation with its
    // anchor so the host can open its colour/texture picker; mode changes report the options.
    CLASS(NLS_UI_API BackgroundField final, ElementType("BackgroundField")) : public UIElement
    {
    public:
        GENERATED_BODY()
        FUNCTION() static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        { return new BackgroundField(std::move(name), nodeGuid); }
        explicit BackgroundField(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());

        void Synchronize(const BackgroundFieldOptions& options);
        [[nodiscard]] const BackgroundFieldOptions& GetOptions() const { return m_options; }
        void ApplyModeEdit();

        std::function<void(const BackgroundFieldOptions& options)> OnBackgroundChanged;
        std::function<void(NLS::Maths::Vector2 anchor)> OnOpenEditor;

    private:
        void ResolveChildren();
        void RefreshPreview();

        BackgroundFieldOptions m_options{};
        UIElement* m_preview = nullptr;
        Dropdown* m_modeDropdown = nullptr;
    };
}
