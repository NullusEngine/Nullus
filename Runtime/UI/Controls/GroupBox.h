#pragma once

#include "UI/Core/UIElement.h"

#include "Controls/GroupBox.generated.h"
#include "Reflection/Macros.h"

#include <memory>
#include <string>

namespace NLS::UI
{
    class Label;

    // A titled, bordered container: a caption row over a content panel. The border and fill
    // come from the style, like every other panel; this control owns only the
    // title-over-content arrangement.
    CLASS(NLS_UI_API GroupBox final, ElementType("GroupBox")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new GroupBox(std::move(name), nodeGuid);
        }

        explicit GroupBox(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~GroupBox() override = default;

        GroupBox(const GroupBox&) = delete;
        GroupBox& operator=(const GroupBox&) = delete;

        void SetTitle(std::string title);
        void SetTitleProperty(std::string title);
        [[nodiscard]] const std::string& GetTitle() const { return m_title; }
        void SetText(std::string text) override { SetTitle(std::move(text)); }
        [[nodiscard]] const std::string& GetText() const override { return m_title; }

        void AddContent(std::unique_ptr<UIElement> content);
        [[nodiscard]] UIElement* GetContent() const { return m_content; }

    private:
        Label* m_titleLabel = nullptr;
        UIElement* m_content = nullptr;

        PROPERTY(DisplayName("Title"), Getter(GetTitle), Setter(SetTitleProperty))
        std::string m_title;
    };
}
