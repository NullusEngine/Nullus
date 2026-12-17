#include "UI/UIDocumentNodeEdit.h"

#include <algorithm>
#include <mutex>
#include <optional>

#include <Inspector/EditorReflection.h>
#include <Inspector/PropertyTypeTraits.h>
#include <Reflection/ReflectionDatabase.h>

#include "UI/UIDocumentDesignerModel.h"

namespace NLS::Editor
{
    namespace
    {
        void ApplyVector2(
            UIDocumentDesignerModel& model,
            const char* path,
            const Maths::Vector2& value,
            const bool recordUndo)
        {
            model.SetNodePropertyOnSelection(
                path,
                value,
                recordUndo);
        }

        void ApplyColor(
            UIDocumentDesignerModel& model,
            const char* path,
            const Maths::Color& value,
            const bool recordUndo)
        {
            model.SetNodePropertyOnSelection(
                path,
                value,
                recordUndo);
        }
    }

    inline void RegisterUIDocumentInspectorReflection(
        meta::ReflectionDatabase& db,
        const meta::ReflectionRegistrationPhase phase)
    {
        NLS_META_EXTERNAL_BEGIN(NLS::Editor::UIDocumentLayoutModeEdit)
            metaExternalType.SetEnum<UIDocumentLayoutModeEdit>(metaExternalTypeName, {
                { "Absolute", UIDocumentLayoutModeEdit::Absolute },
                { "Stack", UIDocumentLayoutModeEdit::Stack },
                { "Flex", UIDocumentLayoutModeEdit::Flex },
                { "Grid", UIDocumentLayoutModeEdit::Grid },
                { "Overlay", UIDocumentLayoutModeEdit::Overlay },
                { "Scroll", UIDocumentLayoutModeEdit::Scroll }
            });
        NLS_META_EXTERNAL_END();

        NLS_META_EXTERNAL_BEGIN(NLS::Editor::UIDocumentDirectionEdit)
            metaExternalType.SetEnum<UIDocumentDirectionEdit>(metaExternalTypeName, {
                { "Vertical", UIDocumentDirectionEdit::Vertical },
                { "Horizontal", UIDocumentDirectionEdit::Horizontal }
            });
        NLS_META_EXTERNAL_END();

        NLS_META_EXTERNAL_BEGIN(NLS::Editor::UIDocumentAlignEdit)
            metaExternalType.SetEnum<UIDocumentAlignEdit>(metaExternalTypeName, {
                { "Start", UIDocumentAlignEdit::Start },
                { "Center", UIDocumentAlignEdit::Center },
                { "End", UIDocumentAlignEdit::End },
                { "Stretch", UIDocumentAlignEdit::Stretch }
            });
        NLS_META_EXTERNAL_END();

        NLS_META_EXTERNAL_BEGIN(NLS::Editor::UIDocumentElementEdit)
            NLS_META_EXTERNAL_FIELD(std::string, name);
            NLS_META_EXTERNAL_FIELD(std::string, className);
        NLS_META_EXTERNAL_END();

        NLS_META_EXTERNAL_BEGIN(NLS::Editor::UIDocumentRectEdit)
            NLS_META_EXTERNAL_FIELD(NLS::Maths::Vector2, anchorMin);
            NLS_META_EXTERNAL_FIELD(NLS::Maths::Vector2, anchorMax);
            NLS_META_EXTERNAL_FIELD(NLS::Maths::Vector2, pivot);
            NLS_META_EXTERNAL_FIELD(NLS::Maths::Vector2, offsetMin);
            NLS_META_EXTERNAL_FIELD(NLS::Maths::Vector2, offsetMax);
            NLS_META_EXTERNAL_FIELD(NLS::Maths::Vector2, size);
            NLS_META_EXTERNAL_FIELD(NLS::Maths::Vector2, minSize);
            NLS_META_EXTERNAL_FIELD(NLS::Maths::Vector2, maxSize);
            NLS_META_EXTERNAL_FIELD(float, aspectRatio);
        NLS_META_EXTERNAL_END();

        NLS_META_EXTERNAL_BEGIN(NLS::Editor::UIDocumentLayoutEdit)
            NLS_META_EXTERNAL_FIELD(UIDocumentLayoutModeEdit, mode);
            NLS_META_EXTERNAL_FIELD(UIDocumentDirectionEdit, direction);
            NLS_META_EXTERNAL_FIELD(UIDocumentAlignEdit, align);
            NLS_META_EXTERNAL_FIELD(float, spacing);
            NLS_META_EXTERNAL_FIELD(float, flexGrow);
            NLS_META_EXTERNAL_FIELD(uint32_t, gridColumns);
            NLS_META_EXTERNAL_FIELD(NLS::Maths::Vector2, padding);
            NLS_META_EXTERNAL_FIELD(NLS::Maths::Vector2, margin);
            NLS_META_EXTERNAL_FIELD(bool, clipChildren);
        NLS_META_EXTERNAL_END();

        NLS_META_EXTERNAL_BEGIN(NLS::Editor::UIDocumentStyleEdit)
            NLS_META_EXTERNAL_FIELD(NLS::Maths::Color, backgroundColor);
            NLS_META_EXTERNAL_FIELD(NLS::Maths::Color, color);
            NLS_META_EXTERNAL_FIELD(float, opacity);
            NLS_META_EXTERNAL_FIELD(bool, visible);
            NLS_META_EXTERNAL_FIELD(bool, enabled);
            NLS_META_EXTERNAL_FIELD(bool, interactive);
        NLS_META_EXTERNAL_END();

        NLS_META_EXTERNAL_BEGIN(NLS::Editor::UIDocumentContentEdit)
            NLS_META_EXTERNAL_FIELD(std::string, text);
            NLS_META_EXTERNAL_FIELD(bool, password);
            NLS_META_EXTERNAL_FIELD(NLS::UI::UITextureReference, texture);
            NLS_META_EXTERNAL_FIELD(NLS::UI::UIFontReference, font);
            NLS_META_EXTERNAL_FIELD(NLS::Editor::UIDocumentNineSliceEdit, nineSlice);
            NLS_META_EXTERNAL_FIELD(uint64_t, fontAssetId);
            NLS_META_EXTERNAL_FIELD(uint32_t, fontPixelSize);
            NLS_META_EXTERNAL_FIELD(bool, requiresRenderTarget);
        NLS_META_EXTERNAL_END();

        NLS_META_EXTERNAL_BEGIN(NLS::Editor::UIDocumentNineSliceEdit)
            NLS_META_EXTERNAL_FIELD(float, left);
            NLS_META_EXTERNAL_FIELD(float, top);
            NLS_META_EXTERNAL_FIELD(float, right);
            NLS_META_EXTERNAL_FIELD(float, bottom);
        NLS_META_EXTERNAL_END();
    }

    NLS_META_EXTERNAL_MODULE(RegisterUIDocumentInspectorReflection)

    void EnsureUIDocumentInspectorReflection()
    {
        (void)meta::ReflectionDatabase::Instance();
        static std::once_flag once;
        std::call_once(once, []()
        {
            RegisterEditorStructMetadata(
                NLS_TYPEOF(UIDocumentElementEdit),
                {
                    { "name", "Name" },
                    { "className", "Class" }
                });
            RegisterEditorStructMetadata(
                NLS_TYPEOF(UIDocumentRectEdit),
                {
                    { "anchorMin", "Anchor Min" },
                    { "anchorMax", "Anchor Max" },
                    { "pivot", "Pivot" },
                    { "offsetMin", "Offset Min" },
                    { "offsetMax", "Offset Max" },
                    { "size", "Size" },
                    { "minSize", "Min Size" },
                    { "maxSize", "Max Size" },
                    { "aspectRatio", "Aspect" }
                });
            RegisterEditorStructMetadata(
                NLS_TYPEOF(UIDocumentLayoutEdit),
                {
                    { "mode", "Mode" },
                    { "direction", "Direction" },
                    { "align", "Align" },
                    { "spacing", "Spacing" },
                    { "flexGrow", "Flex Grow" },
                    { "gridColumns", "Columns" },
                    { "padding", "Padding" },
                    { "margin", "Margin" },
                    { "clipChildren", "Clip Children" }
                });
            RegisterEditorStructMetadata(
                NLS_TYPEOF(UIDocumentStyleEdit),
                {
                    { "backgroundColor", "Background" },
                    { "color", "Text Color" },
                    { "opacity", "Opacity", "", false, 0.0f, 1.0f },
                    { "visible", "Visible" },
                    { "enabled", "Enabled" },
                    { "interactive", "Interactive" }
                });
            RegisterEditorStructMetadata(
                NLS_TYPEOF(UIDocumentNineSliceEdit),
                {
                    { "left", "Left" },
                    { "top", "Top" },
                    { "right", "Right" },
                    { "bottom", "Bottom" }
                });
            RegisterEditorStructMetadata(
                NLS_TYPEOF(UIDocumentContentEdit),
                {
                    { "text", "Text", "", true },
                    { "password", "Password" },
                    { "texture", "Texture" },
                    { "font", "Font" },
                    { "nineSlice", "Nine Slice" },
                    { "fontAssetId", "Legacy Font ID" },
                    { "fontPixelSize", "Pixel Size", "", false, 1.0f, 512.0f },
                    { "requiresRenderTarget", "Render Target" }
                });
        });
    }

    bool IsTextLikeElement(const std::string_view type)
    {
        return type == "Text" || type == "RichText" || type == "Button" ||
            type == "TextField" || type == "Dropdown";
    }

    const char* ToNxmlKeyword(const UIDocumentLayoutModeEdit value)
    {
        switch (value)
        {
        case UIDocumentLayoutModeEdit::Absolute: return "Absolute";
        case UIDocumentLayoutModeEdit::Stack: return "Stack";
        case UIDocumentLayoutModeEdit::Flex: return "Flex";
        case UIDocumentLayoutModeEdit::Grid: return "Grid";
        case UIDocumentLayoutModeEdit::Overlay: return "Overlay";
        case UIDocumentLayoutModeEdit::Scroll: return "Scroll";
        }
        return "Absolute";
    }

    const char* ToNxmlKeyword(const UIDocumentDirectionEdit value)
    {
        return value == UIDocumentDirectionEdit::Horizontal ? "Horizontal" : "Vertical";
    }

    const char* ToNxmlKeyword(const UIDocumentAlignEdit value)
    {
        switch (value)
        {
        case UIDocumentAlignEdit::Start: return "Start";
        case UIDocumentAlignEdit::Center: return "Center";
        case UIDocumentAlignEdit::End: return "End";
        case UIDocumentAlignEdit::Stretch: return "Stretch";
        }
        return "Start";
    }

    UIDocumentLayoutModeEdit LayoutModeFromNxmlKeyword(const std::string_view value)
    {
        if (value == "Stack") return UIDocumentLayoutModeEdit::Stack;
        if (value == "Flex") return UIDocumentLayoutModeEdit::Flex;
        if (value == "Grid") return UIDocumentLayoutModeEdit::Grid;
        if (value == "Overlay") return UIDocumentLayoutModeEdit::Overlay;
        if (value == "Scroll") return UIDocumentLayoutModeEdit::Scroll;
        return UIDocumentLayoutModeEdit::Absolute;
    }

    UIDocumentDirectionEdit DirectionFromNxmlKeyword(const std::string_view value)
    {
        return value == "Horizontal"
            ? UIDocumentDirectionEdit::Horizontal
            : UIDocumentDirectionEdit::Vertical;
    }

    UIDocumentAlignEdit AlignFromNxmlKeyword(const std::string_view value)
    {
        if (value == "Center") return UIDocumentAlignEdit::Center;
        if (value == "End") return UIDocumentAlignEdit::End;
        if (value == "Stretch") return UIDocumentAlignEdit::Stretch;
        return UIDocumentAlignEdit::Start;
    }

    UIDocumentElementEdit ReadElementEdit(const UI::VisualElementAsset& node)
    {
        UIDocumentElementEdit value;
        value.name = node.name;
        for (const auto& className : node.classes)
        {
            if (!value.className.empty())
                value.className += ' ';
            value.className += className;
        }
        return value;
    }

    UIDocumentRectEdit ReadRectEdit(const UI::VisualElementAsset& node)
    {
        const auto& layout = node.layout;
        return {layout.anchorMin, layout.anchorMax, layout.pivot, layout.offsetMin, layout.offsetMax,
            layout.size, layout.minSize, layout.maxSize, layout.aspectRatio};
    }

    UIDocumentLayoutEdit ReadLayoutEdit(const UI::VisualElementAsset& node)
    {
        const auto& layout = node.layout;
        UIDocumentLayoutEdit value;
        switch (layout.mode)
        {
        case UI::UILayoutMode::Absolute: value.mode = UIDocumentLayoutModeEdit::Absolute; break;
        case UI::UILayoutMode::Stack: value.mode = UIDocumentLayoutModeEdit::Stack; break;
        case UI::UILayoutMode::Flex: value.mode = UIDocumentLayoutModeEdit::Flex; break;
        case UI::UILayoutMode::Grid: value.mode = UIDocumentLayoutModeEdit::Grid; break;
        case UI::UILayoutMode::Overlay: value.mode = UIDocumentLayoutModeEdit::Overlay; break;
        case UI::UILayoutMode::Scroll: value.mode = UIDocumentLayoutModeEdit::Scroll; break;
        }
        value.direction = layout.direction == UI::UIStackDirection::Horizontal
            ? UIDocumentDirectionEdit::Horizontal : UIDocumentDirectionEdit::Vertical;
        switch (layout.align)
        {
        case UI::UIAlign::Start: value.align = UIDocumentAlignEdit::Start; break;
        case UI::UIAlign::Center: value.align = UIDocumentAlignEdit::Center; break;
        case UI::UIAlign::End: value.align = UIDocumentAlignEdit::End; break;
        case UI::UIAlign::Stretch: value.align = UIDocumentAlignEdit::Stretch; break;
        }
        value.spacing = layout.spacing;
        value.flexGrow = layout.flexGrow;
        value.gridColumns = layout.gridColumns;
        value.padding = layout.padding;
        value.margin = layout.margin;
        value.clipChildren = layout.clipChildren;
        return value;
    }

    UIDocumentStyleEdit ReadStyleEdit(const UI::VisualElementAsset& node)
    {
        const auto& style = node.style;
        return {style.backgroundColor, style.color, style.opacity, style.visible,
            style.enabled, style.interactive};
    }

    UIDocumentContentEdit ReadContentEdit(const UI::VisualElementAsset& node)
    {
        UIDocumentContentEdit value;
        value.text = node.text;
        value.password = node.passwordMode;
        value.texture = node.texture;
        value.font = node.font;
        value.nineSlice = {node.nineSlice.left, node.nineSlice.top, node.nineSlice.right, node.nineSlice.bottom};
        value.fontAssetId = node.fontAssetId;
        value.fontPixelSize = node.fontPixelSize;
        value.requiresRenderTarget = node.requiresRenderTarget;
        return value;
    }

    void ApplyElementEdit(
        UIDocumentDesignerModel& model,
        const UIDocumentElementEdit& value,
        const std::vector<std::string>& changedPaths,
        const bool recordUndo)
    {
        if (UIDocumentEditChanged(changedPaths, "name"))
            model.SetNodePropertyOnSelection("name", value.name, recordUndo, "Rename UI Element");
        if (UIDocumentEditChanged(changedPaths, "className"))
            model.SetNodePropertyOnSelection("className", value.className, recordUndo, "Edit UI Class");
    }

    void ApplyRectEdit(
        UIDocumentDesignerModel& model,
        const UIDocumentRectEdit& value,
        const std::vector<std::string>& changedPaths,
        const bool recordUndo)
    {
        if (UIDocumentEditChanged(changedPaths, "anchorMin"))
            ApplyVector2(model, "layout.anchorMin", value.anchorMin, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "anchorMax"))
            ApplyVector2(model, "layout.anchorMax", value.anchorMax, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "pivot"))
            ApplyVector2(model, "layout.pivot", value.pivot, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "offsetMin"))
            ApplyVector2(model, "layout.offsetMin", value.offsetMin, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "offsetMax"))
            ApplyVector2(model, "layout.offsetMax", value.offsetMax, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "size"))
            ApplyVector2(model, "layout.size", value.size, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "minSize"))
            ApplyVector2(model, "layout.minSize", value.minSize, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "maxSize"))
            ApplyVector2(model, "layout.maxSize", value.maxSize, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "aspectRatio"))
            model.SetNodePropertyOnSelection("layout.aspectRatio", value.aspectRatio, recordUndo);
    }

    void ApplyLayoutEdit(
        UIDocumentDesignerModel& model,
        const UIDocumentLayoutEdit& value,
        const std::vector<std::string>& changedPaths,
        const bool recordUndo)
    {
        if (UIDocumentEditChanged(changedPaths, "mode"))
        {
            model.SetNodePropertyOnSelection(
                "layout.mode",
                std::string(ToNxmlKeyword(value.mode)),
                recordUndo,
                "Edit UI Layout Mode");
        }
        if (UIDocumentEditChanged(changedPaths, "direction"))
        {
            model.SetNodePropertyOnSelection(
                "layout.direction",
                std::string(ToNxmlKeyword(value.direction)),
                recordUndo,
                "Edit UI Layout Direction");
        }
        if (UIDocumentEditChanged(changedPaths, "align"))
        {
            model.SetNodePropertyOnSelection(
                "layout.align",
                std::string(ToNxmlKeyword(value.align)),
                recordUndo,
                "Edit UI Layout Align");
        }
        if (UIDocumentEditChanged(changedPaths, "spacing"))
            model.SetNodePropertyOnSelection("layout.spacing", value.spacing, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "flexGrow"))
            model.SetNodePropertyOnSelection("layout.flexGrow", value.flexGrow, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "gridColumns"))
            model.SetNodePropertyOnSelection("layout.gridColumns", value.gridColumns, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "padding"))
            ApplyVector2(model, "layout.padding", value.padding, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "margin"))
            ApplyVector2(model, "layout.margin", value.margin, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "clipChildren"))
            model.SetNodePropertyOnSelection("layout.clipChildren", value.clipChildren, recordUndo);
    }

    void ApplyStyleEdit(
        UIDocumentDesignerModel& model,
        const UIDocumentStyleEdit& value,
        const std::vector<std::string>& changedPaths,
        const bool recordUndo)
    {
        if (UIDocumentEditChanged(changedPaths, "backgroundColor"))
            ApplyColor(model, "style.backgroundColor", value.backgroundColor, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "color"))
            ApplyColor(model, "style.color", value.color, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "opacity"))
            model.SetNodePropertyOnSelection("style.opacity", value.opacity, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "visible"))
            model.SetNodePropertyOnSelection("style.visible", value.visible, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "enabled"))
            model.SetNodePropertyOnSelection("style.enabled", value.enabled, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "interactive"))
            model.SetNodePropertyOnSelection("style.interactive", value.interactive, recordUndo);
    }

    void ApplyContentEdit(
        UIDocumentDesignerModel& model,
        const UIDocumentContentEdit& value,
        const std::vector<std::string>& changedPaths,
        const bool recordUndo)
    {
        if (UIDocumentEditChanged(changedPaths, "text"))
            model.SetNodePropertyOnSelection("text", value.text, recordUndo, "Edit UI Text");
        if (UIDocumentEditChanged(changedPaths, "password"))
            model.SetNodePropertyOnSelection("password", value.password, recordUndo);

        const bool textureChanged = UIDocumentEditChanged(changedPaths, "texture");
        if (textureChanged || UIDocumentEditChanged(changedPaths, "texture.assetId"))
        {
            model.SetNodePropertyOnSelection(
                "texture.assetId",
                value.texture.GetAssetIdString(),
                recordUndo,
                "Edit UI Texture");
        }
        if (textureChanged || UIDocumentEditChanged(changedPaths, "texture.subAssetKey"))
        {
            model.SetNodePropertyOnSelection(
                "texture.subAssetKey",
                value.texture.GetSubAssetKey(),
                recordUndo,
                "Edit UI Texture");
        }
        if (textureChanged || UIDocumentEditChanged(changedPaths, "texture.path"))
        {
            model.SetNodePropertyOnSelection(
                "texture.path",
                value.texture.GetResourcePath(),
                recordUndo,
                "Edit UI Texture");
        }

        const bool fontChanged = UIDocumentEditChanged(changedPaths, "font");
        if (fontChanged || UIDocumentEditChanged(changedPaths, "font.assetId"))
        {
            model.SetNodePropertyOnSelection(
                "font.assetId",
                value.font.GetAssetIdString(),
                recordUndo,
                "Edit UI Font");
        }
        if (fontChanged || UIDocumentEditChanged(changedPaths, "font.subAssetKey"))
        {
            model.SetNodePropertyOnSelection(
                "font.subAssetKey",
                value.font.GetSubAssetKey(),
                recordUndo,
                "Edit UI Font");
        }
        if (fontChanged || UIDocumentEditChanged(changedPaths, "font.path"))
        {
            model.SetNodePropertyOnSelection(
                "font.path",
                value.font.GetResourcePath(),
                recordUndo,
                "Edit UI Font");
        }

        const bool nineSliceChanged = UIDocumentEditChanged(changedPaths, "nineSlice");
        if (nineSliceChanged || UIDocumentEditChanged(changedPaths, "nineSlice.left"))
        {
            model.SetNodePropertyOnSelection(
                "nineSlice.left",
                value.nineSlice.left,
                recordUndo,
                "Edit UI Nine Slice");
        }
        if (nineSliceChanged || UIDocumentEditChanged(changedPaths, "nineSlice.top"))
        {
            model.SetNodePropertyOnSelection(
                "nineSlice.top",
                value.nineSlice.top,
                recordUndo,
                "Edit UI Nine Slice");
        }
        if (nineSliceChanged || UIDocumentEditChanged(changedPaths, "nineSlice.right"))
        {
            model.SetNodePropertyOnSelection(
                "nineSlice.right",
                value.nineSlice.right,
                recordUndo,
                "Edit UI Nine Slice");
        }
        if (nineSliceChanged || UIDocumentEditChanged(changedPaths, "nineSlice.bottom"))
        {
            model.SetNodePropertyOnSelection(
                "nineSlice.bottom",
                value.nineSlice.bottom,
                recordUndo,
                "Edit UI Nine Slice");
        }

        if (UIDocumentEditChanged(changedPaths, "fontAssetId"))
            model.SetNodePropertyOnSelection("fontAssetId", value.fontAssetId, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "fontPixelSize"))
            model.SetNodePropertyOnSelection("fontPixelSize", value.fontPixelSize, recordUndo);
        if (UIDocumentEditChanged(changedPaths, "requiresRenderTarget"))
        {
            model.SetNodePropertyOnSelection(
                "requiresRenderTarget",
                value.requiresRenderTarget,
                recordUndo);
        }
    }

    const std::vector<UIDocumentEditField>& GetUIDocumentEditFields()
    {
        static const std::vector<UIDocumentEditField> fields {
            { "name", "name" },
            { "className", "className" },
            { "anchorMin", "layout.anchorMin" },
            { "anchorMax", "layout.anchorMax" },
            { "pivot", "layout.pivot" },
            { "offsetMin", "layout.offsetMin" },
            { "offsetMax", "layout.offsetMax" },
            { "size", "layout.size" },
            { "minSize", "layout.minSize" },
            { "maxSize", "layout.maxSize" },
            { "aspectRatio", "layout.aspectRatio" },
            { "mode", "layout.mode" },
            { "direction", "layout.direction" },
            { "align", "layout.align" },
            { "spacing", "layout.spacing" },
            { "flexGrow", "layout.flexGrow" },
            { "gridColumns", "layout.gridColumns" },
            { "padding", "layout.padding" },
            { "margin", "layout.margin" },
            { "clipChildren", "layout.clipChildren" },
            { "backgroundColor", "style.backgroundColor" },
            { "color", "style.color" },
            { "opacity", "style.opacity" },
            { "visible", "style.visible" },
            { "enabled", "style.enabled" },
            { "interactive", "style.interactive" },
            { "text", "text" },
            { "password", "password" },
            { "texture", "texture.assetId" },
            { "font", "font.assetId" },
            { "nineSlice", "nineSlice.left" },
            { "fontAssetId", "fontAssetId" },
            { "fontPixelSize", "fontPixelSize" },
            { "requiresRenderTarget", "requiresRenderTarget" }
        };
        return fields;
    }

    bool UIDocumentEditChanged(
        const std::vector<std::string>& changedPaths,
        const std::string_view field)
    {
        return std::any_of(
            changedPaths.begin(),
            changedPaths.end(),
            [field](const std::string& path)
            {
                return path == field || path.ends_with("." + std::string(field));
            });
    }
}
