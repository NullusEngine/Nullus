#include "UI/Controls/TemplateContainer.h"

namespace NLS::UI
{
TemplateContainer::TemplateContainer(std::string name, const NLS::Guid nodeGuid)
    : UIElement(UIElementType::TemplateContainer, std::move(name), nodeGuid)
{
    AddClass("template-container");
}

void TemplateContainer::SetTemplatePath(std::string path)
{
    if (m_templatePath == path)
        return;
    m_templatePath = std::move(path);
    Rebuild();
}

void TemplateContainer::SetTemplateFactory(std::function<std::unique_ptr<UIElement>()> factory)
{
    m_factory = std::move(factory);
    Rebuild();
}

void TemplateContainer::Rebuild()
{
    ClearChildren();
    m_templateRoot = nullptr;
    if (!m_factory)
        return;
    auto root = m_factory();
    if (root)
        m_templateRoot = &AddChild(std::move(root));
    MarkLayoutDirty();
    MarkPaintDirty();
}
}
