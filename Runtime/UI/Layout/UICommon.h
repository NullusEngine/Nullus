#pragma once

#include "Color.h"
#include "Guid.h"
#include "Rect.h"
#include "Vector2.h"
#include "UI/UIDef.h"
#include "Reflection/Macros.h"

#include <algorithm>
#include <cmath>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#if !defined(__REFLECTION_PARSER__)
#include "Layout/UICommon.generated.h"
#endif

namespace NLS::UI
{
    // What an element's rectangle must answer that a bare Rect does not. These live beside the type
    // rather than on it: NLS::Maths::Rect is engine-wide geometry and has no opinion about hit testing
    // or insets, so the UI semantics stay here instead of being pushed onto every consumer of Rect.
    //
    // Not constexpr: NLS::Maths::Vector2 has user-provided constructors and is therefore not a literal
    // type. These run once per hit test and once per layout pass, so the cost is not a reason to keep a
    // private copy of Vector2 around just to make them compile-time.
    [[nodiscard]] inline bool ContainsPoint(const NLS::Maths::Rect& rect, const NLS::Maths::Vector2 point)
    {
        return point.x >= rect.x && point.y >= rect.y &&
            point.x <= rect.x + rect.width && point.y <= rect.y + rect.height;
    }

    [[nodiscard]] inline NLS::Maths::Rect InsetRect(
        const NLS::Maths::Rect& rect,
        const float left, const float top, const float right, const float bottom)
    {
        return NLS::Maths::Rect {
            rect.x + left,
            rect.y + top,
            (std::max)(0.0f, rect.width - left - right),
            (std::max)(0.0f, rect.height - top - bottom) };
    }

    // Not every NLS::Maths::Color is opaque and not every call site passes one; the renderer wants four floats.
    [[nodiscard]] inline std::array<float, 4> ToArray(const NLS::Maths::Color& colour)
    {
        return { colour.r, colour.g, colour.b, colour.a };
    }

    // Nine-slice borders in document pixels. Zero means a plain stretched quad.
    STRUCT(NLS_UI_API UIInsets)
    {
        GENERATED_BODY()
        PROPERTY() float left = 0.0f;
        PROPERTY() float top = 0.0f;
        PROPERTY() float right = 0.0f;
        PROPERTY() float bottom = 0.0f;

        [[nodiscard]] constexpr bool IsZero() const
        {
            return left <= 0.0f && top <= 0.0f && right <= 0.0f && bottom <= 0.0f;
        }

        friend constexpr bool operator==(const UIInsets&, const UIInsets&) = default;
    };

    enum class UIElementType : uint8_t
    {
        Panel,
        Image,
        NineSlice,
        Text,
        RichText,
        Button,
        Toggle,
        Slider,
        ProgressBar,
        TextField,
        Dropdown,
        ScrollView,
        Scrollbar,
        ListView,
        // A row that expands to reveal its children. Distinct from a plain Panel because the row itself is
        // the control: clicking it selects, clicking its arrow expands.
        TreeNode,
        // A header that reveals or hides its content container.
        Foldout,
        // A push button that repeats while held.
        RepeatButton,
        // A range with two draggable handles.
        MinMaxSlider,
        // A container whose children come from a template.
        TemplateContainer,
        // A message box with a title/message row.
        HelpBox,
        // A strip of tabs and the selected page.
        TabView,
        // One header in a TabView.
        Tab,
        // Text fields with a typed identity/value.
        Hash128Field,
        GUIDField,
        EntityIdField,
        // A group of mutually exclusive options.
        RadioButtonGroup,
        // A row of buttons where one is current.
        ButtonStripField,
        // Composite containers.
        TwoPaneSplitView,
        GenericDropdownMenu,
        Toolbar,
        TabDragger,
        TreeView,
        BaseTreeView,
        GridViewControl,
        // Numeric compound fields.
        QuaternionEulerField,
        BoundsField,
        BoundsIntField,
        MaskField,
        Mask64Field,
        // An element that draws a list of primitives it was given rather than a rectangle.
        //
        // A status bar's warning triangle, a spinner's arc and a progress bar are geometry, not a
        // rectangle with a texture, and every other element type here reduces to one or the other.
        // This type carries the primitives themselves, so a host that needs a shape no longer has to
        // draw it through its own image API.
        Shape,
        GroupBox,
        TextArea,
        ToolbarButton,
        ToolbarToggle,
        ToolbarMenu,
        ToolbarSearchField,
        EnumField,
        ColorField,
        ObjectField,
        // A preview of an animation curve; clicking opens the curve editor.
        CurveField,
        // A preview bar of a gradient; clicking opens the gradient editor.
        GradientField,
        // An interactive curve graph: draggable keys and tangents.
        CurveEditor,
        FloatField,
        IntegerField,
        DoubleField,
        LongField,
        UnsignedIntegerField,
        UnsignedLongField,
        Vector2Field,
        Vector3Field,
        Vector4Field,
        Vector2IntField,
        Vector3IntField,
        RectField,
        RectIntField,
        TagField,
        LayerField,
        LayerMaskField,
        PropertyField,
        DisclosureArrow,
        SliderInt,
        Box,
        RadioButton,
        PopupField,
        CursorField,
        FontField,
        FontDefinitionField,
        RatioField,
        AnimationIterationCountField,
        BackgroundField,
        CategoryDropdownField,
        LoadableSceneIdField,
        LoadableObjectIdField,
        ToolbarSpacer,
        ToolbarBreadcrumbs,
        ToolbarPopupSearchField,
        AnimationClipField,
        AngleField,
        LengthField,
        TimeValueField,
        EnumToggleField,
        ScaleField,
        RotateField,
        TranslateField,
        NodeCanvas,
        MultiColumnTreeView,
        Unknown,
    };

    enum class UILayoutMode : uint8_t
    {
        Absolute,
        Stack,
        Flex,
        Grid,
        Overlay,
        Scroll
    };

    // How one column of a grid gets its width.
    enum class UIGridColumnKind : uint8_t
    {
        // The same width as every other column; the grid divides its content equally.
        Same,
        // The extent it is given.
        Fixed,
        // A share of what is left after the fixed columns and the gaps, normalised against the other proportional
        // columns.
        Proportional,
        // A share of what is left, taken by whichever column asked. A table with one Stretch column is the common case:
        // the name column is fixed and the value column takes everything else.
        Stretch
    };

    enum class UIStackDirection : uint8_t
    {
        Horizontal,
        Vertical
    };

    enum class UIAlign : uint8_t
    {
        Start,
        Center,
        End,
        Stretch
    };

    enum class UIJustify : uint8_t
    {
        Start,
        Center,
        End,
        SpaceBetween,
        SpaceAround
    };

    enum class UIAlignSelf : uint8_t
    {
        Auto,
        Start,
        Center,
        End,
        Stretch
    };

    enum class UIFlexWrap : uint8_t
    {
        NoWrap,
        Wrap
    };

    enum class UIPositionType : uint8_t
    {
        Relative,
        Absolute
    };

    enum class UIDisplay : uint8_t
    {
        Flex,
        None
    };

    enum class UIOverflow : uint8_t
    {
        Visible,
        Hidden,
        Scroll
    };

    // Which elements the pointer can target. Ignore keeps the element and its children painted but removes the
    // element itself from hit testing; a decorative overlay can therefore pass clicks through to what it covers.
    enum class UIPickingMode : uint8_t
    {
        Position,
        Ignore
    };

    // Declarative hints for a renderer that may cache or batch differently per subtree.
    enum class UIUsageHints : uint32_t
    {
        None = 0u,
        DynamicTransform = 1u << 0u,
        GroupTransform = 1u << 1u,
        MaskContainer = 1u << 2u,
        DynamicColor = 1u << 3u
    };

    // A 2D transform in the element's parent space. Rotation is radians; scale is per-axis.
    struct UITransform2D
    {
        NLS::Maths::Vector2 translation{ 0.0f, 0.0f };
        NLS::Maths::Vector2 scale{ 1.0f, 1.0f };
        float rotation = 0.0f;

        [[nodiscard]] bool IsIdentity() const
        {
            return translation.x == 0.0f && translation.y == 0.0f &&
                scale.x == 1.0f && scale.y == 1.0f && rotation == 0.0f;
        }

        [[nodiscard]] NLS::Maths::Vector2 Apply(const NLS::Maths::Vector2 point) const
        {
            const NLS::Maths::Vector2 scaled{ point.x * scale.x, point.y * scale.y };
            const float cosine = std::cos(rotation);
            const float sine = std::sin(rotation);
            return { scaled.x * cosine - scaled.y * sine + translation.x,
                scaled.x * sine + scaled.y * cosine + translation.y };
        }

        // parent.Combine(child): the child transform expressed in the parent's parent space.
        [[nodiscard]] static UITransform2D Combine(const UITransform2D& parent, const UITransform2D& child)
        {
            const float cosine = std::cos(parent.rotation);
            const float sine = std::sin(parent.rotation);
            const NLS::Maths::Vector2 scaled{ child.translation.x * parent.scale.x,
                child.translation.y * parent.scale.y };
            const NLS::Maths::Vector2 rotated{ scaled.x * cosine - scaled.y * sine,
                scaled.x * sine + scaled.y * cosine };
            return { parent.translation + rotated,
                { parent.scale.x * child.scale.x, parent.scale.y * child.scale.y },
                parent.rotation + child.rotation };
        }
    };

    enum class UIAccessibilityRole : uint8_t
    {
        None,
        Button,
        Label,
        TextField,
        Toggle,
        Slider,
        Image,
        Panel,
        Group,
        List,
        Tree
    };

    // Snapshot of what the renderer needs for one element after style/layout. It is filled by the render-data pass and
    // is read-only to controls.
    struct UIRenderData
    {
        UITransform2D worldTransform{};
        NLS::Maths::Rect worldClip{};
        float opacity = 1.0f;
        bool visible = false;
    };

    constexpr UIUsageHints operator|(const UIUsageHints lhs, const UIUsageHints rhs)
    {
        return static_cast<UIUsageHints>(
            static_cast<uint32_t>(lhs) | static_cast<uint32_t>(rhs));
    }

    constexpr UIUsageHints operator&(const UIUsageHints lhs, const UIUsageHints rhs)
    {
        return static_cast<UIUsageHints>(
            static_cast<uint32_t>(lhs) & static_cast<uint32_t>(rhs));
    }

    //
    // Written as a value rather than as three parallel arrays, because a column is one decision: a table that mixes a
    // fixed name column with a stretching value column says so a column at a time, and a caller that has to keep three
    // arrays in step is a caller that will let them drift.
    struct UIGridColumn
    {
        UIGridColumnKind kind = UIGridColumnKind::Same;
        // The extent for a Fixed column, in layout units.
        float extent = 0.0f;
        // The share for a Proportional column. Shares are normalised against the sum of the other proportional columns,
        // so `{2, 1}` and `{0.66f, 0.33f}` describe the same table.
        float weight = 1.0f;
        /// @brief Compares the column sizing policy and dimensions.
        friend bool operator==(const UIGridColumn&, const UIGridColumn&) = default;

        [[nodiscard]] static UIGridColumn Same()
        {
            return {};
        }

        [[nodiscard]] static UIGridColumn Fixed(const float extent)
        {
            UIGridColumn column;
            column.kind = UIGridColumnKind::Fixed;
            column.extent = extent;
            return column;
        }

        [[nodiscard]] static UIGridColumn Proportional(const float weight)
        {
            UIGridColumn column;
            column.kind = UIGridColumnKind::Proportional;
            column.weight = weight;
            return column;
        }

        [[nodiscard]] static UIGridColumn Stretch()
        {
            UIGridColumn column;
            column.kind = UIGridColumnKind::Stretch;
            column.weight = 1.0f;
            return column;
        }
    };
    /** @brief Unit of a resolved stylesheet dimension. Unspecified preserves native layout defaults. */
    enum class UILengthUnit : uint8_t
    {
        Unspecified,
        Pixel,
        Percent,
        Auto,
        None
    };

    /** @brief Units retained until Yoga knows the containing block and display scale. */
    struct UILayoutLengthUnits
    {
        UILengthUnit width = UILengthUnit::Unspecified;
        UILengthUnit height = UILengthUnit::Unspecified;
        UILengthUnit minWidth = UILengthUnit::Unspecified;
        UILengthUnit maxWidth = UILengthUnit::Unspecified;
        UILengthUnit minHeight = UILengthUnit::Unspecified;
        UILengthUnit maxHeight = UILengthUnit::Unspecified;
        UILengthUnit flexBasis = UILengthUnit::Unspecified;
        /// @brief Compares every length unit used to calculate layout.
        friend bool operator==(const UILayoutLengthUnits&, const UILayoutLengthUnits&) = default;
    };

    STRUCT(NLS_UI_API UILayoutParams)
    {
        GENERATED_BODY()
        UILayoutMode mode = UILayoutMode::Absolute;
        UIStackDirection direction = UIStackDirection::Vertical;
        NLS::Maths::Vector2 anchorMin { 0.0f, 0.0f };
        NLS::Maths::Vector2 anchorMax { 0.0f, 0.0f };
        NLS::Maths::Vector2 pivot { 0.0f, 0.0f };
        NLS::Maths::Vector2 offsetMin { 0.0f, 0.0f };
        NLS::Maths::Vector2 offsetMax { 0.0f, 0.0f };
        NLS::Maths::Vector2 size { 0.0f, 0.0f };
        NLS::Maths::Vector2 minSize { 0.0f, 0.0f };
        NLS::Maths::Vector2 maxSize { 0.0f, 0.0f };
        NLS::Maths::Vector2 margin { 0.0f, 0.0f };
        NLS::Maths::Vector2 padding { 0.0f, 0.0f };
        // Per-edge values, used when the corresponding mask bit is set. The mask
        // distinguishes an explicit 0 from "use the uniform margin/padding".
        NLS::Maths::Vector4 marginEdges { 0.0f, 0.0f, 0.0f, 0.0f };
        NLS::Maths::Vector4 paddingEdges { 0.0f, 0.0f, 0.0f, 0.0f };
        uint32_t marginEdgeMask = 0u;
        uint32_t paddingEdgeMask = 0u;
        // left, top, right, bottom for positioned elements.
        NLS::Maths::Vector4 positionEdges { 0.0f, 0.0f, 0.0f, 0.0f };
        uint32_t positionEdgeMask = 0u;
        // A value of zero disables aspect-ratio enforcement.  Keeping this
        // on the shared layout record lets containers and leaf controls apply
        // the same constraint during both measure and arrange.
        PROPERTY() float aspectRatio = 0.0f;
        PROPERTY() float spacing = 0.0f;
        PROPERTY() float flexGrow = 0.0f;
        // Full flex alignment. Defaults preserve the old stack behaviour; setting these opts into the reference
        // flex semantics.
        PROPERTY() float flexShrink = 0.0f;
        // Negative means automatic basis.
        PROPERTY() float flexBasis = -1.0f;
        UIJustify justify = UIJustify::Start;
        UIAlignSelf alignSelf = UIAlignSelf::Auto;
        UIAlign alignContent = UIAlign::Start;
        UIFlexWrap wrap = UIFlexWrap::NoWrap;
        UIPositionType positionType = UIPositionType::Relative;
        UIDisplay display = UIDisplay::Flex;
        UIOverflow overflow = UIOverflow::Visible;
        PROPERTY() uint32_t gridColumns = 1u;
        // How the columns of a grid divide its width.
        //
        // The same keeps every column the same width, which is what a table of numbers wants. The others exist because an
        // editor's property table is not: the name column is a fixed width and the value column takes the rest, so that
        // rows of wildly different values still line up with their labels.
        //
        // A grid whose columns are specified but whose count disagrees falls back to the same width: a caller that says
        // "three columns" and gives four specs has contradicted itself, and guessing which it meant would put cells in
        // the wrong place.
        UIAlign align = UIAlign::Start;
        PROPERTY() bool clipChildren = false;
        // One entry per column, in order. Empty means the columns are all the same width, which is what every grid built
        // before this field existed asked for.
        std::vector<UIGridColumn> gridColumnWidths;
        UILayoutLengthUnits lengthUnits;
        /// @brief Compares the complete resolved layout, including grid tracks and length units.
        friend bool operator==(const UILayoutParams&, const UILayoutParams&) = default;
    };

    enum class UITextAlign : uint8_t
    {
        Left,
        Center,
        Right
    };

    enum class UITextWhiteSpace : uint8_t
    {
        Normal,
        NoWrap
    };

    enum class UITextOverflowPosition : uint8_t
    {
        Start,
        Middle,
        End
    };

    enum class UIFontStyle : uint8_t
    {
        Normal,
        Bold,
        Italic,
        BoldItalic
    };

    enum class UITextOverflow : uint8_t
    {
        Clip,
        Ellipsis
    };

    enum class UIEasing : uint8_t
    {
        Linear,
        EaseIn,
        EaseOut,
        EaseInOut
    };

    enum UIStyleTransitionProperty : uint32_t
    {
        TransitionNone = 0u,
        TransitionBackgroundColor = 1u << 0u,
        TransitionColor = 1u << 1u,
        TransitionOpacity = 1u << 2u,
        TransitionCornerRadius = 1u << 3u,
        TransitionBorder = 1u << 4u,
        TransitionTranslate = 1u << 5u,
        TransitionScale = 1u << 6u,
        TransitionRotate = 1u << 7u,
        TransitionAll = 0xffu
    };

    enum class UIBackgroundSizeMode : uint8_t
    {
        Auto,
        Cover,
        Contain
    };

    struct UIStyleTransitionSpec
    {
        uint32_t properties = 0u;
        float duration = 0.0f;
        float delay = 0.0f;
        UIEasing easing = UIEasing::Linear;
    };

    enum class UICursor : uint8_t
    {
        Default,
        Text,
        Pointer,
        Move,
        ResizeHorizontal,
        ResizeVertical,
        NotAllowed,
        NumericDrag
    };

    /** @brief A single outer shadow in logical units. Zero color alpha disables drawing. */
    struct UIBoxShadow
    {
        NLS::Maths::Vector2 offset{0.0f, 0.0f};
        float blur = 0.0f;
        float spread = 0.0f;
        NLS::Maths::Color color{0.0f, 0.0f, 0.0f, 0.0f};

        friend bool operator==(const UIBoxShadow&, const UIBoxShadow&) = default;
    };

    STRUCT(NLS_UI_API UIStyle)
    {
        GENERATED_BODY()
        NLS::Maths::Color backgroundColor { 0.0f, 0.0f, 0.0f, 0.0f };
        NLS::Maths::Color color { 1.0f, 1.0f, 1.0f, 1.0f };
        // Whether a rule or caller explicitly set the text colour. Inheritance only supplies a value when the
        // child has no specified colour of its own.
        bool colorSpecified = false;
        // True when the current text colour came from an ancestor rather than an authored rule.
        // It lets the next frame replace the inherited value when the ancestor changes while still
        // preserving an explicit child override.
        bool colorInherited = false;
        // Corner radius in surface pixels. The shared background fill uses it instead of a plain quad, which gives
        // buttons, rows and cards the rounded frame the old hub drew without each control re-implementing it.
        float cornerRadius = 0.0f;
        UIBoxShadow boxShadow;
        // Geometry generated at a variable scale can keep the same NSS shadow proportions.
        float boxShadowScale = 1.0f;
        // Top-left, top-right, bottom-right, bottom-left. When any component is
        // non-zero it is used instead of the uniform cornerRadius.
        NLS::Maths::Vector4 cornerRadii { 0.0f, 0.0f, 0.0f, 0.0f };
        PROPERTY() float borderWidth = 0.0f;
        PROPERTY() NLS::Maths::Color borderColor { 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY() NLS::Maths::Color borderTopColor { 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY() NLS::Maths::Color borderRightColor { 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY() NLS::Maths::Color borderBottomColor { 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY() NLS::Maths::Color borderLeftColor { 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY() float borderTopWidth = 0.0f;
        PROPERTY() float borderRightWidth = 0.0f;
        PROPERTY() float borderBottomWidth = 0.0f;
        PROPERTY() float borderLeftWidth = 0.0f;
        bool borderTopWidthSpecified = false;
        bool borderRightWidthSpecified = false;
        bool borderBottomWidthSpecified = false;
        bool borderLeftWidthSpecified = false;
        bool borderTopColorSpecified = false;
        bool borderRightColorSpecified = false;
        bool borderBottomColorSpecified = false;
        bool borderLeftColorSpecified = false;
        // Registered UI texture used as a background image. The id is a render
        // texture handle, so NSS uses a numeric reference and hosts bind assets.
        PROPERTY() uint64_t backgroundImageTextureId = 0u;
        uint32_t backgroundImageGeneration = 0u;
        PROPERTY() NLS::Maths::Vector4 backgroundImageUv { 0.0f, 0.0f, 1.0f, 1.0f };
        PROPERTY() NLS::Maths::Color backgroundImageTint { 1.0f, 1.0f, 1.0f, 1.0f };
        // Image slice borders in texture pixels: left, bottom, right, top.
        NLS::Maths::Vector4 sliceInsets { 0.0f, 0.0f, 0.0f, 0.0f };
        NLS::Maths::Vector2 backgroundSize { 0.0f, 0.0f };
        UIBackgroundSizeMode backgroundSizeMode = UIBackgroundSizeMode::Auto;
        float backgroundImageWidth = 0.0f;
        float backgroundImageHeight = 0.0f;
        std::string backgroundImagePath;
        std::string fontAssetPath;
        NLS::Maths::Vector2 backgroundPosition { 0.0f, 0.0f };
        bool backgroundRepeatX = false;
        bool backgroundRepeatY = false;
        UICursor cursor = UICursor::Default;
        PROPERTY() uint64_t fontAssetId = 0u;
        PROPERTY() uint32_t fontSize = 16u;
        PROPERTY() uint32_t fontWeight = 400u;
        PROPERTY() std::string fontFamily;
        PROPERTY() std::string fontVariant;
        PROPERTY() float lineHeight = 0.0f;
        PROPERTY() float textIndent = 0.0f;
        PROPERTY() std::string textDecoration;
        PROPERTY() std::string textTransform;
        PROPERTY() std::string verticalAlign;
        PROPERTY() int32_t zIndex = 0;
        PROPERTY() std::string backgroundAttachment;
        PROPERTY() std::string borderStyle;
        PROPERTY() std::string listStyle;
        PROPERTY() std::string listStyleImage;
        PROPERTY() std::string listStylePosition;
        PROPERTY() std::string listStyleType;
        PROPERTY() std::string filter;
        PROPERTY() std::string clip;
        PROPERTY() std::string strokeDasharray;
        PROPERTY() float strokeDashoffset = 0.0f;
        PROPERTY() float strokeWidth = 0.0f;
        PROPERTY() std::string clear;
        PROPERTY() std::string floatMode;
        PROPERTY() std::string pageBreakAfter;
        PROPERTY() std::string pageBreakBefore;
        PROPERTY() std::string size;
        UIFontStyle fontStyle = UIFontStyle::Normal;
        UITextAlign textAlign = UITextAlign::Left;
        PROPERTY() float letterSpacing = 0.0f;
        PROPERTY() float wordSpacing = 0.0f;
        UITextWhiteSpace whiteSpace = UITextWhiteSpace::Normal;
        UITextOverflow textOverflow = UITextOverflow::Clip;
        float paragraphSpacing = 0.0f;
        UITextOverflowPosition textOverflowPosition = UITextOverflowPosition::End;
        NLS::Maths::Vector2 translate { 0.0f, 0.0f };
        NLS::Maths::Vector2 scale { 1.0f, 1.0f };
        float rotate = 0.0f;
        NLS::Maths::Vector2 transformOrigin { 0.5f, 0.5f };
        uint32_t transitionProperties = 0u;
        float transitionDuration = 0.0f;
        float transitionDelay = 0.0f;
        UIEasing transitionEasing = UIEasing::Linear;
        std::vector<UIStyleTransitionSpec> transitionSpecs;
        float textOutlineWidth = 0.0f;
        NLS::Maths::Color textOutlineColor { 0.0f, 0.0f, 0.0f, 1.0f };
        NLS::Maths::Vector2 textShadowOffset { 1.0f, 1.0f };
        float textShadowBlur = 0.0f;
        NLS::Maths::Color textShadowColor { 0.0f, 0.0f, 0.0f, 0.0f };
        bool fontSpecified = false;
        bool fontSizeSpecified = false;
        bool fontInherited = false;
        // Presence flags for the text properties that inherit. The element's authored base carries these; a rule
        // that sets the property also sets the flag in the resolved style, so descendants inherit the rule's value.
        // They are intentionally separate from color/font above, whose flags predate the authored/resolved split.
        bool fontStyleSpecified = false;
        bool textAlignSpecified = false;
        bool whiteSpaceSpecified = false;
        bool textOverflowSpecified = false;
        bool textOverflowPositionSpecified = false;
        bool lineHeightSpecified = false;
        bool letterSpacingSpecified = false;
        bool wordSpacingSpecified = false;
        bool paragraphSpacingSpecified = false;
        bool textIndentSpecified = false;
        bool textTransformSpecified = false;
        PROPERTY() float opacity = 1.0f;
        PROPERTY() bool visible = true;
        PROPERTY() bool enabled = true;
        PROPERTY() bool interactive = false;
        // Keeps the distinction between an omitted JSON property and an
        // explicit false override.  Element defaults are applied only when
        // this flag is false.
        bool interactiveSpecified = false;
        bool focusRingVisible = false;
    };

    // Public style-value name used by callers that reason in terms of the style
    // interface rather than the concrete resolved storage.
    using IStyle = UIStyle;

    [[nodiscard]] inline const char* ToString(const UIElementType type)
    {
        switch (type)
        {
        case UIElementType::Panel: return "Panel";
        case UIElementType::Image: return "Image";
        case UIElementType::NineSlice: return "NineSlice";
        case UIElementType::Text: return "Text";
        case UIElementType::RichText: return "RichText";
        case UIElementType::Button: return "Button";
        case UIElementType::Toggle: return "Toggle";
        case UIElementType::Slider: return "Slider";
        case UIElementType::ProgressBar: return "ProgressBar";
        case UIElementType::TextField: return "TextField";
        case UIElementType::Dropdown: return "Dropdown";
        case UIElementType::ScrollView: return "ScrollView";
        case UIElementType::Scrollbar: return "Scrollbar";
        case UIElementType::ListView: return "ListView";
        case UIElementType::TreeNode: return "TreeNode";
        case UIElementType::Foldout: return "Foldout";
        case UIElementType::RepeatButton: return "RepeatButton";
        case UIElementType::MinMaxSlider: return "MinMaxSlider";
        case UIElementType::TemplateContainer: return "TemplateContainer";
        case UIElementType::HelpBox: return "HelpBox";
        case UIElementType::TabView: return "TabView";
        case UIElementType::Tab: return "Tab";
        case UIElementType::Hash128Field: return "Hash128Field";
        case UIElementType::GUIDField: return "GUIDField";
        case UIElementType::EntityIdField: return "EntityIdField";
        case UIElementType::RadioButtonGroup: return "RadioButtonGroup";
        case UIElementType::ButtonStripField: return "ButtonStripField";
        case UIElementType::QuaternionEulerField: return "QuaternionEulerField";
        case UIElementType::BoundsField: return "BoundsField";
        case UIElementType::BoundsIntField: return "BoundsIntField";
        case UIElementType::MaskField: return "MaskField";
        case UIElementType::Mask64Field: return "Mask64Field";
        case UIElementType::TwoPaneSplitView: return "TwoPaneSplitView";
        case UIElementType::GenericDropdownMenu: return "GenericDropdownMenu";
        case UIElementType::Toolbar: return "Toolbar";
        case UIElementType::TabDragger: return "TabDragger";
        case UIElementType::TreeView: return "TreeView";
        case UIElementType::BaseTreeView: return "BaseTreeView";
        case UIElementType::GridViewControl: return "GridViewControl";
        case UIElementType::Shape: return "Shape";
        case UIElementType::GroupBox: return "GroupBox";
        case UIElementType::TextArea: return "TextArea";
        case UIElementType::ToolbarButton: return "ToolbarButton";
        case UIElementType::ToolbarToggle: return "ToolbarToggle";
        case UIElementType::ToolbarMenu: return "ToolbarMenu";
        case UIElementType::ToolbarSearchField: return "ToolbarSearchField";
        case UIElementType::EnumField: return "EnumField";
        case UIElementType::ColorField: return "ColorField";
        case UIElementType::ObjectField: return "ObjectField";
        case UIElementType::CurveField: return "CurveField";
        case UIElementType::GradientField: return "GradientField";
        case UIElementType::CurveEditor: return "CurveEditor";
        case UIElementType::FloatField: return "FloatField";
        case UIElementType::IntegerField: return "IntegerField";
        case UIElementType::DoubleField: return "DoubleField";
        case UIElementType::LongField: return "LongField";
        case UIElementType::UnsignedIntegerField: return "UnsignedIntegerField";
        case UIElementType::UnsignedLongField: return "UnsignedLongField";
        case UIElementType::Vector2Field: return "Vector2Field";
        case UIElementType::Vector3Field: return "Vector3Field";
        case UIElementType::Vector4Field: return "Vector4Field";
        case UIElementType::Vector2IntField: return "Vector2IntField";
        case UIElementType::Vector3IntField: return "Vector3IntField";
        case UIElementType::RectField: return "RectField";
        case UIElementType::RectIntField: return "RectIntField";
        case UIElementType::TagField: return "TagField";
        case UIElementType::LayerField: return "LayerField";
        case UIElementType::LayerMaskField: return "LayerMaskField";
        case UIElementType::PropertyField: return "PropertyField";
        case UIElementType::DisclosureArrow: return "DisclosureArrow";
        case UIElementType::SliderInt: return "SliderInt";
        case UIElementType::Box: return "Box";
        case UIElementType::RadioButton: return "RadioButton";
        case UIElementType::PopupField: return "PopupField";
        case UIElementType::CursorField: return "CursorField";
        case UIElementType::FontField: return "FontField";
        case UIElementType::FontDefinitionField: return "FontDefinitionField";
        case UIElementType::RatioField: return "RatioField";
        case UIElementType::AnimationIterationCountField: return "AnimationIterationCountField";
        case UIElementType::BackgroundField: return "BackgroundField";
        case UIElementType::CategoryDropdownField: return "CategoryDropdownField";
        case UIElementType::LoadableSceneIdField: return "LoadableSceneIdField";
        case UIElementType::LoadableObjectIdField: return "LoadableObjectIdField";
        case UIElementType::ToolbarSpacer: return "ToolbarSpacer";
        case UIElementType::ToolbarBreadcrumbs: return "ToolbarBreadcrumbs";
        case UIElementType::ToolbarPopupSearchField: return "ToolbarPopupSearchField";
        case UIElementType::AnimationClipField: return "AnimationClipField";
        case UIElementType::AngleField: return "AngleField";
        case UIElementType::LengthField: return "LengthField";
        case UIElementType::TimeValueField: return "TimeValueField";
        case UIElementType::EnumToggleField: return "EnumToggleField";
        case UIElementType::ScaleField: return "ScaleField";
        case UIElementType::RotateField: return "RotateField";
        case UIElementType::TranslateField: return "TranslateField";
        case UIElementType::NodeCanvas: return "NodeCanvas";
        case UIElementType::MultiColumnTreeView: return "MultiColumnTreeView";
        case UIElementType::Unknown: break;
        }
        return "Unknown";
    }

    [[nodiscard]] inline UIElementType ElementTypeFromString(std::string_view text)
    {
        const auto equal = [text](std::string_view candidate)
        {
            return text == candidate;
        };
        for (const auto type : {
            UIElementType::Panel, UIElementType::Image, UIElementType::NineSlice,
            UIElementType::Text, UIElementType::RichText, UIElementType::Button,
            UIElementType::Toggle, UIElementType::Slider,
            UIElementType::ProgressBar, UIElementType::TextField, UIElementType::Dropdown,
            UIElementType::ScrollView, UIElementType::Scrollbar, UIElementType::ListView,
            UIElementType::TreeNode, UIElementType::Foldout,
            UIElementType::RepeatButton, UIElementType::MinMaxSlider,
            UIElementType::TemplateContainer, UIElementType::HelpBox,
            UIElementType::TabView, UIElementType::Tab,
            UIElementType::Hash128Field, UIElementType::GUIDField,
            UIElementType::EntityIdField, UIElementType::RadioButtonGroup,
            UIElementType::ButtonStripField,
            UIElementType::QuaternionEulerField, UIElementType::BoundsField,
            UIElementType::BoundsIntField, UIElementType::MaskField,
            UIElementType::Mask64Field,
            UIElementType::TwoPaneSplitView, UIElementType::GenericDropdownMenu,
            UIElementType::Toolbar, UIElementType::TabDragger,
            UIElementType::TreeView, UIElementType::BaseTreeView,
            UIElementType::GridViewControl,
            UIElementType::Shape, UIElementType::GroupBox, UIElementType::TextArea,
            UIElementType::ToolbarButton, UIElementType::ToolbarToggle,
            UIElementType::ToolbarMenu, UIElementType::ToolbarSearchField,
            UIElementType::EnumField, UIElementType::ColorField, UIElementType::ObjectField,
            UIElementType::CurveField, UIElementType::GradientField, UIElementType::CurveEditor,
            UIElementType::FloatField, UIElementType::IntegerField, UIElementType::DoubleField,
            UIElementType::LongField, UIElementType::UnsignedIntegerField,
            UIElementType::UnsignedLongField, UIElementType::Vector2Field,
            UIElementType::Vector3Field, UIElementType::Vector4Field,
            UIElementType::Vector2IntField, UIElementType::Vector3IntField,
            UIElementType::RectField, UIElementType::RectIntField, UIElementType::TagField,
            UIElementType::LayerField, UIElementType::LayerMaskField,
            UIElementType::PropertyField, UIElementType::DisclosureArrow, UIElementType::SliderInt,
            UIElementType::Box, UIElementType::RadioButton, UIElementType::PopupField,
            UIElementType::CursorField, UIElementType::FontField,
            UIElementType::FontDefinitionField, UIElementType::RatioField,
            UIElementType::AnimationIterationCountField, UIElementType::BackgroundField,
            UIElementType::CategoryDropdownField, UIElementType::LoadableSceneIdField,
            UIElementType::LoadableObjectIdField, UIElementType::ToolbarSpacer,
            UIElementType::ToolbarBreadcrumbs, UIElementType::ToolbarPopupSearchField,
            UIElementType::AnimationClipField, UIElementType::AngleField,
            UIElementType::LengthField, UIElementType::TimeValueField,
            UIElementType::EnumToggleField, UIElementType::ScaleField, UIElementType::RotateField,
            UIElementType::TranslateField, UIElementType::NodeCanvas,
            UIElementType::MultiColumnTreeView })
        {
            if (equal(ToString(type)))
                return type;
        }
        return UIElementType::Unknown;
    }

    [[nodiscard]] inline UILayoutMode LayoutModeFromString(std::string_view text)
    {
        if (text == "Stack") return UILayoutMode::Stack;
        if (text == "Flex") return UILayoutMode::Flex;
        if (text == "Grid") return UILayoutMode::Grid;
        if (text == "Overlay") return UILayoutMode::Overlay;
        if (text == "Scroll") return UILayoutMode::Scroll;
        return UILayoutMode::Absolute;
    }
}
