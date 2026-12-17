#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <Math/Color.h>
#include <Math/Vector2.h>
#include <Reflection/ExternalReflectionRegistration.h>

#include <UI/Documents/VisualTreeAsset.h>

namespace NLS::Editor
{
    class UIDocumentDesignerModel;

    // Editor-only reflected view models for the UI document inspector.
    //
    // These are transient inspector values backed by the authored asset.
    // Changes are written back through UIDocumentDesignerModel so validation,
    // global undo and the runtime schema stay authoritative.

    enum class UIDocumentLayoutModeEdit : uint8_t
    {
        Absolute,
        Stack,
        Flex,
        Grid,
        Overlay,
        Scroll
    };

    enum class UIDocumentDirectionEdit : uint8_t
    {
        Vertical,
        Horizontal
    };

    enum class UIDocumentAlignEdit : uint8_t
    {
        Start,
        Center,
        End,
        Stretch
    };

    struct UIDocumentElementEdit
    {
        std::string name;
        std::string className;
    };

    struct UIDocumentRectEdit
    {
        Maths::Vector2 anchorMin { 0.0f, 0.0f };
        Maths::Vector2 anchorMax { 0.0f, 0.0f };
        Maths::Vector2 pivot { 0.0f, 0.0f };
        Maths::Vector2 offsetMin { 0.0f, 0.0f };
        Maths::Vector2 offsetMax { 0.0f, 0.0f };
        Maths::Vector2 size { 0.0f, 0.0f };
        Maths::Vector2 minSize { 0.0f, 0.0f };
        Maths::Vector2 maxSize { 0.0f, 0.0f };
        float aspectRatio = 0.0f;
    };

    struct UIDocumentLayoutEdit
    {
        UIDocumentLayoutModeEdit mode = UIDocumentLayoutModeEdit::Absolute;
        UIDocumentDirectionEdit direction = UIDocumentDirectionEdit::Vertical;
        UIDocumentAlignEdit align = UIDocumentAlignEdit::Start;
        float spacing = 0.0f;
        float flexGrow = 0.0f;
        uint32_t gridColumns = 1u;
        Maths::Vector2 padding { 0.0f, 0.0f };
        Maths::Vector2 margin { 0.0f, 0.0f };
        bool clipChildren = false;
    };

    struct UIDocumentStyleEdit
    {
        Maths::Color backgroundColor { 0.0f, 0.0f, 0.0f, 0.0f };
        Maths::Color color { 1.0f, 1.0f, 1.0f, 1.0f };
        float opacity = 1.0f;
        bool visible = true;
        bool enabled = true;
        bool interactive = false;
    };

    struct UIDocumentNineSliceEdit
    {
        float left = 0.0f;
        float top = 0.0f;
        float right = 0.0f;
        float bottom = 0.0f;
    };

    struct UIDocumentContentEdit
    {
        std::string text;
        bool password = false;
        NLS::UI::UITextureReference texture;
        NLS::UI::UIFontReference font;
        UIDocumentNineSliceEdit nineSlice;
        uint64_t fontAssetId = 0u;
        uint32_t fontPixelSize = 16u;
        bool requiresRenderTarget = false;
    };

    NLS_META_EXTERNAL_TYPE_NAME(NLS::Editor::UIDocumentLayoutModeEdit)
    NLS_META_EXTERNAL_TYPE_NAME(NLS::Editor::UIDocumentDirectionEdit)
    NLS_META_EXTERNAL_TYPE_NAME(NLS::Editor::UIDocumentAlignEdit)
    NLS_META_EXTERNAL_TYPE_NAME(NLS::Editor::UIDocumentElementEdit)
    NLS_META_EXTERNAL_TYPE_NAME(NLS::Editor::UIDocumentRectEdit)
    NLS_META_EXTERNAL_TYPE_NAME(NLS::Editor::UIDocumentLayoutEdit)
    NLS_META_EXTERNAL_TYPE_NAME(NLS::Editor::UIDocumentStyleEdit)
    NLS_META_EXTERNAL_TYPE_NAME(NLS::Editor::UIDocumentNineSliceEdit)
    NLS_META_EXTERNAL_TYPE_NAME(NLS::Editor::UIDocumentContentEdit)

    // Registers the external types, enum labels and inspector metadata.
    void EnsureUIDocumentInspectorReflection();

    [[nodiscard]] bool IsTextLikeElement(std::string_view type);

    [[nodiscard]] const char* ToNxmlKeyword(UIDocumentLayoutModeEdit value);
    [[nodiscard]] const char* ToNxmlKeyword(UIDocumentDirectionEdit value);
    [[nodiscard]] const char* ToNxmlKeyword(UIDocumentAlignEdit value);
    [[nodiscard]] UIDocumentLayoutModeEdit LayoutModeFromNxmlKeyword(std::string_view value);
    [[nodiscard]] UIDocumentDirectionEdit DirectionFromNxmlKeyword(std::string_view value);
    [[nodiscard]] UIDocumentAlignEdit AlignFromNxmlKeyword(std::string_view value);

    // Reads the node's authored values and runtime defaults.
    [[nodiscard]] UIDocumentElementEdit ReadElementEdit(const UI::VisualElementAsset& node);
    [[nodiscard]] UIDocumentRectEdit ReadRectEdit(const UI::VisualElementAsset& node);
    [[nodiscard]] UIDocumentLayoutEdit ReadLayoutEdit(const UI::VisualElementAsset& node);
    [[nodiscard]] UIDocumentStyleEdit ReadStyleEdit(const UI::VisualElementAsset& node);
    [[nodiscard]] UIDocumentContentEdit ReadContentEdit(const UI::VisualElementAsset& node);

    // Applies only the fields reported by ReflectedPropertyEdit::paths. All
    // calls go through SetNodePropertyOnSelection, so multi-selection edits are
    // written as one document transaction by the caller.
    void ApplyElementEdit(
        UIDocumentDesignerModel& model,
        const UIDocumentElementEdit& value,
        const std::vector<std::string>& changedPaths,
        bool recordUndo);
    void ApplyRectEdit(
        UIDocumentDesignerModel& model,
        const UIDocumentRectEdit& value,
        const std::vector<std::string>& changedPaths,
        bool recordUndo);
    void ApplyLayoutEdit(
        UIDocumentDesignerModel& model,
        const UIDocumentLayoutEdit& value,
        const std::vector<std::string>& changedPaths,
        bool recordUndo);
    void ApplyStyleEdit(
        UIDocumentDesignerModel& model,
        const UIDocumentStyleEdit& value,
        const std::vector<std::string>& changedPaths,
        bool recordUndo);
    void ApplyContentEdit(
        UIDocumentDesignerModel& model,
        const UIDocumentContentEdit& value,
        const std::vector<std::string>& changedPaths,
        bool recordUndo);

    // Reflected field name → .ui JSON path. Kept as data so tests can assert
    // full coverage against UIDocumentDesignerModel::IsSupportedPropertyPath.
    struct UIDocumentEditField
    {
        const char* field;
        const char* jsonPath;
    };
    [[nodiscard]] const std::vector<UIDocumentEditField>& GetUIDocumentEditFields();

    // Matches ReflectedPropertyEdit::Changed() semantics (path or *.field).
    [[nodiscard]] bool UIDocumentEditChanged(
        const std::vector<std::string>& changedPaths,
        std::string_view field);
}
