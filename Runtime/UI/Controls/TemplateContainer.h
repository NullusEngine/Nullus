#pragma once

#include "UI/Core/UIElement.h"

#include "Controls/TemplateContainer.generated.h"
#include "Reflection/Macros.h"

#include <functional>
#include <memory>

namespace NLS::UI
{
    // A container whose content is produced from a template. The host owns the
    // template and supplies a factory; the container owns the instantiated root
    // and replaces it when the template path changes.
    CLASS(NLS_UI_API TemplateContainer final, ElementType("TemplateContainer")) : public UIElement
    {
    public:
        GENERATED_BODY()

        FUNCTION()
        static UIElement* ConstructElement(std::string name, NLS::Guid nodeGuid)
        {
            return new TemplateContainer(std::move(name), nodeGuid);
        }

        explicit TemplateContainer(std::string name = {}, NLS::Guid nodeGuid = NLS::Guid::Empty());
        ~TemplateContainer() override = default;

        void SetTemplatePath(std::string path);
        [[nodiscard]] const std::string& GetTemplatePath() const { return m_templatePath; }
        void SetTemplateFactory(std::function<std::unique_ptr<UIElement>()> factory);
        void Rebuild();
        [[nodiscard]] UIElement* GetTemplateRoot() const { return m_templateRoot; }

    private:
        std::string m_templatePath;
        std::function<std::unique_ptr<UIElement>()> m_factory;
        UIElement* m_templateRoot = nullptr;
    };
}
