#pragma once

#include "Settings/EditorSettingObject.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace NLS::Editor
{
class EditorSettingsRegistry
{
public:
    // The process-wide registry both settings windows bind their Inspector
    // backend to. Registration is idempotent, so panels may re-register.
    static EditorSettingsRegistry& SharedRegistry();
    /** @brief Identifies changes to the available settings pages.
     * @return Revision of the registered page list.
     */
    [[nodiscard]] uint64_t GetRevision() const { return m_revision; }
    bool Register(EditorSettingObject p_object);
    bool Contains(std::string_view p_id) const;
    const EditorSettingObject* Find(std::string_view p_id) const;
    const std::vector<EditorSettingObject>& GetObjects() const;
    std::vector<const EditorSettingObject*> GetObjectsByScope(EditorSettingPersistenceScope scope) const;
    std::vector<const EditorSettingObject*> Search(std::string_view p_query) const;
    std::vector<const EditorSettingObject*> SearchByScope(std::string_view p_query,
        EditorSettingPersistenceScope scope) const;
    std::vector<std::string> GetCategories() const;
    void Clear();

private:
    uint64_t m_revision = 1u;
    std::vector<EditorSettingObject> m_objects;
};

std::string NormalizeSettingsSearchText(std::string_view p_text);
}
