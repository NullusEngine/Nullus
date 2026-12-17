#pragma once

#include "UI/UIDef.h"
#include "UI/Core/UIElement.h"
#include "UI/Layout/UICommon.h"

#include <cstddef>
#include <string>
#include <vector>

namespace NLS::UI
{
    // A small selector-chain equivalent for the runtime tree. The reference model exposes a query builder with
    // name/class/type predicates and First/ToList terminators; this type keeps the same shape without expression
    // template machinery.
    class NLS_UI_API UQueryBuilder final
    {
    public:
        explicit UQueryBuilder(UIElement& root);

        UQueryBuilder& Name(std::string name);
        UQueryBuilder& ClassName(std::string className);
        UQueryBuilder& Type(UIElementType type);

        [[nodiscard]] UIElement* First();
        [[nodiscard]] std::vector<UIElement*> ToList();
        [[nodiscard]] std::size_t Count();

    private:
        [[nodiscard]] bool Matches(const UIElement& element) const;
        void Collect(UIElement& element, std::vector<UIElement*>& output, bool firstOnly) const;

        UIElement* m_root = nullptr;
        std::string m_name;
        std::string m_className;
        bool m_hasType = false;
        UIElementType m_type = UIElementType::Unknown;
    };

    [[nodiscard]] NLS_UI_API UQueryBuilder UQuery(UIElement& root);
}
