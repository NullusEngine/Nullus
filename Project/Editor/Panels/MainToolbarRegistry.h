#pragma once

#include <UI/Core/UIElement.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Editor
{
struct ToolbarElementDescriptor
{
    std::string id;
    std::string displayName;
    int order = 0;
    bool visible = true;
    bool overflow = false;
    std::function<void(UI::UIElement&, float)> build;
};

class MainToolbarRegistry final
{
public:
    static MainToolbarRegistry& Get();

    bool Register(ToolbarElementDescriptor descriptor);
    bool Unregister(std::string_view id);
    bool SetVisible(std::string_view id, bool visible);
    bool SetOrder(std::string_view id, int order);
    bool SetOverflow(std::string_view id, bool overflow);

    [[nodiscard]] const std::vector<ToolbarElementDescriptor>& GetElements() const { return m_elements; }
    void Append(UI::UIElement& parent, float width) const;

    bool Load(const std::filesystem::path& path);
    bool Save(const std::filesystem::path& path) const;

private:
    ToolbarElementDescriptor* FindMutable(std::string_view id);
    std::vector<ToolbarElementDescriptor> m_elements;
};
}
