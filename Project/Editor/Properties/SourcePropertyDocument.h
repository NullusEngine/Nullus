#pragma once
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include "Undo/EditorUndoService.h"

namespace NLS::Editor
{
namespace Detail
{
struct SourcePropertyState
{
    std::string id;
    std::filesystem::path path;
    std::string source, savedSource, savedFileHash;
    UndoScopeId scope;
    uint64_t revision = 1;
};
struct EditState;
} // namespace Detail
class SourcePropertyDocument final
{
public:
    explicit SourcePropertyDocument(EditorUndoService* undo = nullptr);
    ~SourcePropertyDocument();
    void New(std::string source);
    bool Load(const std::filesystem::path& path,
        const std::function<bool(std::string_view, std::string&)>& validate = {});
    bool Save(const std::filesystem::path& path = {});
    bool Apply(std::string source, std::string label);
    void MarkSaved();
    bool BeginEdit(std::string label);
    bool PreviewEdit(std::string source);
    bool EndEdit(bool commit = true);
    const std::string& Asset() const
    {
        return m_state->source;
    }
    const std::string& SavedSource() const
    {
        return m_state->savedSource;
    }
    const std::filesystem::path& Path() const
    {
        return m_state->path;
    }
    const std::string& Error() const
    {
        return m_error;
    }
    bool IsDirty() const
    {
        return m_state->source != m_state->savedSource;
    }
    bool IsEditing() const
    {
        return m_edit != nullptr;
    }
    std::weak_ptr<const void> Lifetime() const
    {
        return m_state;
    }
    uint64_t Revision() const
    {
        return m_state->revision;
    }

private:
    void Replace(std::string source, std::filesystem::path path);
    EditorUndoService* m_undo = nullptr;
    std::shared_ptr<Detail::SourcePropertyState> m_state;
    std::shared_ptr<Detail::EditState> m_edit;
    std::optional<UndoEditSession> m_session;
    std::string m_error;
};
} // namespace NLS::Editor
