#pragma once

#include "UI/UIDef.h"
#include "Assets/Asset.h"
#include "UI/Layout/UICommon.h"
#include "Reflection/RuntimeMetaProperties.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#if !defined(__REFLECTION_PARSER__)
#include "Styling/UIStyleSheet.generated.h"
#endif

namespace NLS::UI
{
    class UIElement;

    struct NLS_UI_API UIStyleDiagnostic
    {
        std::string path;
        std::string message;
        bool error = true;
    };

    enum class UIStyleState : uint32_t
    {
        None = 0u,
        Hovered = 1u << 0u,
        Pressed = 1u << 1u,
        Focused = 1u << 2u,
        Disabled = 1u << 3u,
        Checked = 1u << 4u,
        Selected = 1u << 5u,
        Invalid = 1u << 6u
    };

    constexpr UIStyleState operator|(UIStyleState lhs, UIStyleState rhs)
    {
        return static_cast<UIStyleState>(
            static_cast<uint32_t>(lhs) | static_cast<uint32_t>(rhs));
    }

    struct NLS_UI_API UIStylePatch
    {
        std::optional<NLS::Maths::Color> backgroundColor;
        std::optional<NLS::Maths::Color> color;
        std::optional<float> opacity;
        std::optional<bool> visible;
        std::optional<bool> enabled;
        std::optional<bool> interactive;
        std::optional<bool> focusRingVisible;
        std::optional<float> cornerRadius;
        std::optional<UIBoxShadow> boxShadow;
        std::optional<float> cornerTopLeft;
        std::optional<float> cornerTopRight;
        std::optional<float> cornerBottomRight;
        std::optional<float> cornerBottomLeft;
        std::optional<float> borderWidth;
        std::optional<NLS::Maths::Color> borderColor;
        std::optional<NLS::Maths::Color> borderTopColor;
        std::optional<NLS::Maths::Color> borderRightColor;
        std::optional<NLS::Maths::Color> borderBottomColor;
        std::optional<NLS::Maths::Color> borderLeftColor;
        std::optional<float> borderTopWidth;
        std::optional<float> borderRightWidth;
        std::optional<float> borderBottomWidth;
        std::optional<float> borderLeftWidth;
        std::optional<uint64_t> backgroundImageTextureId;
        std::optional<std::string> backgroundImagePath;
        std::optional<NLS::Maths::Vector4> backgroundImageUv;
        std::optional<NLS::Maths::Color> backgroundImageTint;
        std::optional<NLS::Maths::Vector4> sliceInsets;
        std::optional<NLS::Maths::Vector2> backgroundSize;
        std::optional<UIBackgroundSizeMode> backgroundSizeMode;
        std::optional<NLS::Maths::Vector2> backgroundPosition;
        std::optional<bool> backgroundRepeatX;
        std::optional<bool> backgroundRepeatY;
        std::optional<UICursor> cursor;
        std::optional<uint64_t> fontAssetId;
        std::optional<std::string> fontAssetPath;
        std::optional<uint32_t> fontSize;
        std::optional<uint32_t> fontWeight;
        std::optional<std::string> fontFamily;
        std::optional<std::string> fontVariant;
        std::optional<float> lineHeight;
        std::optional<float> textIndent;
        std::optional<std::string> textDecoration;
        std::optional<std::string> textTransform;
        std::optional<std::string> verticalAlign;
        std::optional<int32_t> zIndex;
        std::optional<std::string> backgroundAttachment;
        std::optional<std::string> borderStyle;
        std::optional<std::string> listStyle;
        std::optional<std::string> listStyleImage;
        std::optional<std::string> listStylePosition;
        std::optional<std::string> listStyleType;
        std::optional<std::string> filter;
        std::optional<std::string> clip;
        std::optional<std::string> strokeDasharray;
        std::optional<float> strokeDashoffset;
        std::optional<float> strokeWidth;
        std::optional<std::string> clear;
        std::optional<std::string> floatMode;
        std::optional<std::string> pageBreakAfter;
        std::optional<std::string> pageBreakBefore;
        std::optional<std::string> size;
        std::optional<UIFontStyle> fontStyle;
        std::optional<UITextAlign> textAlign;
        std::optional<float> letterSpacing;
        std::optional<float> wordSpacing;
        std::optional<UITextWhiteSpace> whiteSpace;
        std::optional<UITextOverflow> textOverflow;
        std::optional<float> paragraphSpacing;
        std::optional<UITextOverflowPosition> textOverflowPosition;
        std::optional<float> sliceLeft;
        std::optional<float> sliceBottom;
        std::optional<float> sliceRight;
        std::optional<float> sliceTop;
        std::optional<float> translateX;
        std::optional<float> translateY;
        std::optional<float> scaleX;
        std::optional<float> scaleY;
        std::optional<float> rotate;
        std::optional<float> transformOriginX;
        std::optional<float> transformOriginY;
        std::optional<uint32_t> transitionProperties;
        std::optional<float> transitionDuration;
        std::optional<float> transitionDelay;
        std::optional<UIEasing> transitionEasing;
        std::vector<uint32_t> transitionPropertyMasks;
        std::vector<float> transitionDurations;
        std::vector<float> transitionDelays;
        std::vector<UIEasing> transitionEasings;
        std::optional<float> textOutlineWidth;
        std::optional<NLS::Maths::Color> textOutlineColor;
        std::optional<float> textShadowOffsetX;
        std::optional<float> textShadowOffsetY;
        std::optional<float> textShadowBlur;
        std::optional<NLS::Maths::Color> textShadowColor;
        std::optional<float> flexGrow;
        std::optional<float> flexShrink;
        UILayoutLengthUnits lengthUnits;
        std::optional<float> flexBasis;
        std::optional<float> width;
        std::optional<float> height;
        std::optional<float> minWidth;
        std::optional<float> maxWidth;
        std::optional<float> minHeight;
        std::optional<float> maxHeight;
        std::optional<float> marginLeft;
        std::optional<float> marginTop;
        std::optional<float> marginRight;
        std::optional<float> marginBottom;
        std::optional<float> paddingLeft;
        std::optional<float> paddingTop;
        std::optional<float> paddingRight;
        std::optional<float> paddingBottom;
        std::optional<float> gap;
        std::optional<float> left;
        std::optional<float> top;
        std::optional<float> right;
        std::optional<float> bottom;
        std::optional<UIStackDirection> direction;
        std::optional<UIJustify> justify;
        std::optional<UIAlign> alignItems;
        std::optional<UIAlign> alignContent;
        std::optional<UIAlignSelf> alignSelf;
        std::optional<UIFlexWrap> wrap;
        std::optional<UIDisplay> display;
        std::optional<UIOverflow> overflow;
        std::optional<UIPositionType> positionType;

        void ApplyTo(UIStyle& style) const;
        void ApplyTo(UILayoutParams& layout) const;
    };

    // How two compounds of a complex selector relate. Matches StyleSelectorRelationship: a space is a
    // descendant relationship and `>` a direct-child one.
    enum class UIStyleCombinator : uint8_t
    {
        Descendant,
        Child
    };

    // One compound of a complex selector: `Panel.foo#bar:hover`.
    //
    // The legacy fields on UIStyleSelector describe the subject compound; this is the piece the parser stores for
    // every compound once a selector has ancestors or its subject has more than one qualifier.
    struct NLS_UI_API UIStyleSelectorPart
    {
        std::optional<UIElementType> type;
        // `*` matches any element and adds no type to specificity.
        bool wildcard = false;
        std::string id;
        std::vector<std::string> classes;
        uint32_t requiredStateMask = 0u;
        // States that must NOT be set (`:enabled`, `:inactive`).
        uint32_t negatedStateMask = 0u;
        // `:root` matches the tree's root element.
        bool rootOnly = false;

        [[nodiscard]] int Specificity() const;
        [[nodiscard]] bool Matches(const UIElement& element, uint32_t stateMask) const;
    };

    STRUCT(NLS_UI_API UIStyleSelector)
    {
        GENERATED_BODY()
        // The subject (rightmost) compound, kept as named fields for callers that build a single-compound selector
        // in code. The parser also fills them from the subject, so existing consumers keep reading the same fields.
        std::optional<UIElementType> type;
        PROPERTY(FormerlySerializedAs("class")) std::string className;
        // Additional classes in compound selectors such as .button.primary.
        std::vector<std::string> classNames;
        PROPERTY() std::string id;
        uint32_t requiredStateMask = 0u;
        uint32_t negatedStateMask = 0u;
        bool rootOnly = false;

        // The full complex selector, left-to-right. Empty means the named fields above describe one compound.
        // Otherwise combinators.size() == parts.size() - 1 and combinators[i] relates parts[i] to parts[i + 1].
        std::vector<UIStyleSelectorPart> parts;
        std::vector<UIStyleCombinator> combinators;

        [[nodiscard]] int Specificity() const;
        [[nodiscard]] bool Matches(const UIElement& element, uint32_t stateMask) const;
    };

    using NSSVariables = std::unordered_map<std::string, std::string>;

    /** @brief Authored declaration retained for scoped resolution and serialization. */
    struct NSSDeclaration
    {
        std::string name;
        std::string value;
    };

    struct NLS_UI_API UIStyleRule
    {
        UIStyleSelector selector;
        UIStylePatch patch;
        uint32_t sourceOrder = 0u;
        std::vector<NSSDeclaration> declarations;
        std::shared_ptr<const NSSVariables> defaults;

        /**
         * @brief Collects the custom properties of a matching rule in cascade order.
         * @param variables Local overrides for the current element.
         */
        void CollectVariables(NSSVariables& variables) const;

        /**
         * @brief Applies this rule using the element's computed variable scope.
         * @param variables Properties visible to this element.
         * @param style Optional paint target.
         * @param layout Optional layout target.
         */
        void Apply(const NSSVariables& variables, UIStyle* style, UILayoutParams* layout) const;
    };

    STRUCT(NLS_UI_API UIStyleSheetDefinition)
    {
        GENERATED_BODY()
        PROPERTY() uint32_t version = 1u;
        std::vector<UIStyleRule> rules;
    };

    struct UIStyleResolvedTexture
    {
        uint64_t id = 0u;
        uint32_t generation = 0u;
        uint32_t width = 0u;
        uint32_t height = 0u;
    };

    // Host hook that turns a NSS asset path into a runtime texture or font face.
    // Paths are resolved per style application; a nullopt means "still loading"
    // and the element keeps its previous numeric id.
    struct UIStyleAssetResolver
    {
        std::function<std::optional<UIStyleResolvedTexture>(const std::string&)> texture;
        std::function<std::optional<uint64_t>(const std::string&)> font;
    };

    NLS_UI_API void SetUIStyleAssetResolver(UIStyleAssetResolver resolver);
    NLS_UI_API void ClearUIStyleAssetResolver();

    class NLS_UI_API UIStyleSheet final
    {
    public:
        static constexpr uint32_t CurrentSchemaVersion = 1u;
        using Definition = UIStyleSheetDefinition;

        static std::optional<UIStyleSheet> LoadFromUss(
            std::string_view text,
            std::vector<UIStyleDiagnostic>* diagnostics = nullptr);
        static std::optional<UIStyleSheet> LoadFromFile(
            const std::filesystem::path& path,
            std::vector<UIStyleDiagnostic>* diagnostics = nullptr);
        static std::optional<UIStyleSheet> LoadFromArtifactFile(
            const std::filesystem::path& path,
            std::vector<UIStyleDiagnostic>* diagnostics = nullptr);
        static std::optional<std::string> CanonicalizeSource(
            std::string_view text, std::vector<UIStyleDiagnostic>* diagnostics = nullptr);

        [[nodiscard]] uint32_t GetSchemaVersion() const { return m_definition.version; }
        [[nodiscard]] const std::vector<UIStyleRule>& GetRules() const { return m_definition.rules; }

        // A sheet built from rules in memory rather than from a source file.
        //
        // For a generator -- a theme, a test, a project that computes its rules -- so the rules it produces are
        // the same kind of thing the loader produces. A generator should not have to serialize and parse a text
        // format in between, which would make the two paths disagree about what a rule is.
        [[nodiscard]] static UIStyleSheet FromRules(std::vector<UIStyleRule> rules,
            std::unordered_map<std::string, std::string> variables = {});

        // Custom properties resolved while this sheet was parsed. A catalog or theme
        // can pass them to the next sheet so var() references cross file boundaries.
        [[nodiscard]] const std::unordered_map<std::string, std::string>& GetVariables() const
        {
            return m_variables;
        }

        /**
         * @brief Merges document sheets in cascade order, sharing a single sheet unchanged.
         * @param sheets Styles in document reference order.
         * @return The reusable cascade or null if no rules are present.
         */
        [[nodiscard]] static std::shared_ptr<const UIStyleSheet> Combine(
            const std::vector<std::shared_ptr<const UIStyleSheet>>& sheets);

        [[nodiscard]] UILayoutParams ResolveLayout(
            const UIElement& element,
            UILayoutParams base = {},
            uint32_t stateMask = 0u) const;
        [[nodiscard]] UIStyle Resolve(
            const UIElement& element,
            UIStyle base = {},
            uint32_t stateMask = 0u) const;
        void Apply(UIElement& root, uint32_t stateMask = 0u) const;

    private:
        friend struct UIStyleSheetAsset;
        friend class VisualPanel;
        /// @brief Resolves styles for a panel whose unchanged branches retain their previous cascade.
        /// @param root Root of the retained tree.
        /// @param stateMask Additional selector state.
        /// @param dirtyOnly Whether clean branches can be skipped.
        void ApplyTreeStyles(UIElement& root, uint32_t stateMask, bool dirtyOnly) const;

        Definition m_definition;
        std::unordered_map<std::string, std::string> m_variables;
    };

    // Applies a stack of sheets as one cascade.
    //
    // Applying each sheet in turn -- which is what a document used to do -- gave every rule in a later sheet priority over
    // every rule in an earlier one, including a low-specificity later rule overriding a high-specificity earlier rule.
    // A USS document behaves the other way round: specificity decides across the whole stack and only equal specificity
    // falls back to the later sheet. Combining the rules first is what reproduces that order while keeping one
    // inheritance pass over the tree.
    NLS_UI_API void ApplyStyleSheets(UIElement& root,
        const std::vector<std::shared_ptr<const UIStyleSheet>>& sheets);

    STRUCT(NLS_UI_API UIStyleSheetAsset)
        : Core::BuiltinAsset<Core::AssetType::UIStyleSheet, UIStyleSheet::CurrentSchemaVersion>
    {
        GENERATED_BODY()

        bool Read(std::string_view text, std::vector<UIStyleDiagnostic>* diagnostics);
        const std::string& Source() const { return m_source; }
        void Transfer(Core::ObjectArchive& archive) override;

    private:
        std::string m_source;
    };
}
