#include "Settings/EditorSettingsRegistry.h"

#include <algorithm>
#include <cctype>
#include <set>

#include "Inspector/PropertyTypeTraits.h"

namespace NLS::Editor
{
std::string NormalizeSettingsSearchText(std::string_view p_text)
{
    std::string result;
    result.reserve(p_text.size());
    for (const char raw : p_text)
    {
        const auto ch = static_cast<unsigned char>(raw);
        if (std::isspace(ch) == 0)
            result.push_back(static_cast<char>(std::tolower(ch)));
    }
    return result;
}

EditorSettingsRegistry& EditorSettingsRegistry::SharedRegistry()
{
    static EditorSettingsRegistry registry;
    return registry;
}

bool EditorSettingsRegistry::Register(EditorSettingObject p_object)
{
    if (!p_object.IsValid() || Contains(p_object.id))
        return false;

    m_objects.push_back(std::move(p_object));
    std::sort(
        m_objects.begin(),
        m_objects.end(),
        [](const EditorSettingObject& p_left, const EditorSettingObject& p_right)
        {
            if (p_left.categoryPath != p_right.categoryPath)
                return p_left.categoryPath < p_right.categoryPath;
            if (p_left.displayName != p_right.displayName)
                return p_left.displayName < p_right.displayName;
            return p_left.id < p_right.id;
        });
    ++m_revision;
    return true;
}

bool EditorSettingsRegistry::Contains(std::string_view p_id) const
{
    return Find(p_id) != nullptr;
}

const EditorSettingObject* EditorSettingsRegistry::Find(std::string_view p_id) const
{
    const auto it = std::find_if(
        m_objects.begin(),
        m_objects.end(),
        [p_id](const EditorSettingObject& p_object)
        {
            return p_object.id == p_id;
        });
    return it != m_objects.end() ? &*it : nullptr;
}

const std::vector<EditorSettingObject>& EditorSettingsRegistry::GetObjects() const
{
    return m_objects;
}

std::vector<const EditorSettingObject*> EditorSettingsRegistry::GetObjectsByScope(
    EditorSettingPersistenceScope scope) const
{
    std::vector<const EditorSettingObject*> result;
    for (const auto& object : m_objects)
        if (object.scope == scope)
            result.push_back(&object);
    return result;
}

std::vector<const EditorSettingObject*> EditorSettingsRegistry::Search(std::string_view p_query) const
{
    const auto normalizedQuery = NormalizeSettingsSearchText(p_query);
    std::vector<const EditorSettingObject*> results;

    for (const auto& object : m_objects)
    {
        bool matches = normalizedQuery.empty()
            || NormalizeSettingsSearchText(object.id).find(normalizedQuery) != std::string::npos
            || NormalizeSettingsSearchText(object.displayName).find(normalizedQuery) != std::string::npos
            || NormalizeSettingsSearchText(object.categoryPath).find(normalizedQuery) != std::string::npos;

        if (!matches && object.type.IsValid())
        {
            for (const auto& field : object.type.GetFields())
            {
                if (!field.IsValid())
                    continue;
                const auto metadata = NLS::Editor::BuildEditorPropertyMetadata(field);
                const auto label = metadata.displayName.empty()
                    ? NLS::Editor::FormatInspectorDisplayName(field.GetName())
                    : metadata.displayName;
                if (NormalizeSettingsSearchText(label).find(normalizedQuery) != std::string::npos)
                {
                    matches = true;
                    break;
                }
            }
        }

        if (matches)
            results.push_back(&object);
    }

    return results;
}

std::vector<const EditorSettingObject*> EditorSettingsRegistry::SearchByScope(
    std::string_view p_query, EditorSettingPersistenceScope scope) const
{
    std::vector<const EditorSettingObject*> result;
    for (const auto* object : Search(p_query))
        if (object->scope == scope)
            result.push_back(object);
    return result;
}

std::vector<std::string> EditorSettingsRegistry::GetCategories() const
{
    std::set<std::string> categories;
    for (const auto& object : m_objects)
        categories.insert(object.categoryPath);
    return { categories.begin(), categories.end() };
}

void EditorSettingsRegistry::Clear()
{
    if (m_objects.empty())
        return;
    m_objects.clear();
    ++m_revision;
}
}
