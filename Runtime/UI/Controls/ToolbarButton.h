#pragma once

#include "UI/Controls/Button.h"

#include "Controls/ToolbarButton.generated.h"

namespace NLS::UI
{
    // A toolbar button: a button that may carry an icon, sized for a toolbar strip. 's
    // ToolbarButton is the same arrangement -- an icon in a compact button surface -- and the
    // icon is painted here rather than as a child element so hosts do not lay it out by hand.
    CLASS(NLS_UI_API ToolbarButton, ElementType("ToolbarButton")) : public Button
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new ToolbarButton(std::move(name), nodeGuid);
        }

        explicit ToolbarButton(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~ToolbarButton() override = default;

        ToolbarButton(const ToolbarButton&) = delete;
        ToolbarButton& operator=(const ToolbarButton&) = delete;

        // The icon texture and its size in logical pixels. A zero id clears the icon.
        void SetIcon(uint64_t textureId, uint32_t generation, NLS::Maths::Vector2 size);
        void SetIconTextureId(uint64_t textureId);
        [[nodiscard]] uint64_t GetIconTextureId() const { return m_iconTextureId; }
        [[nodiscard]] uint32_t GetIconGeneration() const { return m_iconGeneration; }
        [[nodiscard]] NLS::Maths::Vector2 GetIconSize() const { return m_iconSize; }

    protected:
        [[nodiscard]] NLS::Maths::Vector2 MeasureContent(NLS::Maths::Vector2 availableContentSize) const override;
        void OnPaint(UiPaintContext& context) const override;

        // The rect the icon paints into: centred when the button carries no text, at the left
        // edge (with the label following) when it does.
        [[nodiscard]] NLS::Maths::Rect IconRect(const NLS::Maths::Rect& rect) const;

    private:
        PROPERTY(DisplayName("Icon Texture"), Getter(GetIconTextureId), Setter(SetIconTextureId))
        uint64_t m_iconTextureId = 0u;
        uint32_t m_iconGeneration = 0u;
        NLS::Maths::Vector2 m_iconSize{ 16.0f, 16.0f };
    };
}
