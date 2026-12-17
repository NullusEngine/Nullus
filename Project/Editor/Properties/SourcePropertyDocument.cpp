#include "Properties/SourcePropertyDocument.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include "Assets/SerializedFile.h"
#include "Rendering/ShaderCompiler/ShaderCompiler.h"

#include <atomic>
#include <fstream>
#include <Guid.h>

namespace NLS::Editor
{
namespace Detail
{
struct EditState
{
    std::weak_ptr<SourcePropertyState> target;
    UndoCommandInfo info;
    std::string before;
    std::string desired;
    std::string applied;
};
} // namespace Detail

namespace
{
using Detail::SourcePropertyState;
std::string HashSource(std::string_view source)
{
    return NLS::Core::ComputeSerializedFilePayloadHash(
        reinterpret_cast<const uint8_t*>(source.data()), source.size());
}
std::string HashFile(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return {};
    const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    return NLS::Core::ComputeSerializedFilePayloadHash(bytes);
}

UndoValidationResult ValidateState(const std::weak_ptr<SourcePropertyState>& target, const UndoScopeId& scope,
                                   const std::string& expected)
{
    const auto state = target.lock();
    if (!state || state->scope != scope)
        return UndoValidationResult::Stale("Property document was closed or replaced");
    if (state->source != expected)
        return UndoValidationResult::Conflict("Property document changed outside this edit");
    return UndoValidationResult::Ready();
}

UndoStartResult Restore(SourcePropertyState& state, const std::string& source)
{
    state.source = source;
    ++state.revision;
    return UndoStartResult::Completed();
}

class DocumentCommand final : public IEditorUndoCommand
{
public:
    DocumentCommand(std::weak_ptr<SourcePropertyState> target, UndoCommandInfo info, std::string before, std::string after)
        : m_target(std::move(target)), m_info(std::move(info)), m_before(std::move(before)), m_after(std::move(after))
    {
        m_info.estimatedBytes = m_before.size() + m_after.size();
    }

    UndoCommandInfo GetInfo() const override
    {
        return m_info;
    }
    UndoValidationResult Validate(UndoDirection direction, const UndoExecutionContext&) const override
    {
        const auto state = m_target.lock();
        // RecordApplied validates a continuous edit in the already-previewed state.
        if (direction == UndoDirection::Redo && state && state->scope == m_info.scopes[0] && state->source == m_after)
            return UndoValidationResult::Ready();
        return ValidateState(m_target, m_info.scopes[0], direction == UndoDirection::Undo ? m_after : m_before);
    }
    UndoStartResult Apply(UndoDirection direction, const UndoExecutionContext&, UndoCompletion) override
    {
        const auto state = m_target.lock();
        if (!state)
            return UndoStartResult::Failed("Property document is closed");
        return Restore(*state, direction == UndoDirection::Undo ? m_before : m_after);
    }
    bool TryMergeFrom(const IEditorUndoCommand&) override
    {
        return false;
    }

private:
    std::weak_ptr<SourcePropertyState> m_target;
    UndoCommandInfo m_info;
    std::string m_before;
    std::string m_after;
};

class DocumentEdit final : public IEditorUndoEdit
{
public:
    explicit DocumentEdit(std::shared_ptr<Detail::EditState> edit)
        : m_edit(std::move(edit))
    {
    }
    UndoValidationResult Validate(const UndoExecutionContext&) const override
    {
        return ValidateState(m_edit->target, m_edit->info.scopes[0], m_edit->applied);
    }
    UndoStartResult Preview(const UndoExecutionContext&, UndoCompletion) override
    {
        const auto state = m_edit->target.lock();
        if (!state)
            return UndoStartResult::Failed("Property document is closed");
        const auto result = Restore(*state, m_edit->desired);
        if (result.state == UndoStartState::Completed)
            m_edit->applied = m_edit->desired;
        return result;
    }
    UndoStartResult Cancel(const UndoExecutionContext&, UndoCompletion) override
    {
        const auto state = m_edit->target.lock();
        if (!state)
            return UndoStartResult::Failed("Property document is closed");
        const auto result = Restore(*state, m_edit->before);
        if (result.state == UndoStartState::Completed)
            m_edit->applied = m_edit->before;
        return result;
    }
    bool HasChanges() const override
    {
        return m_edit->before != m_edit->applied;
    }
    UndoCommandPtr BuildCommand() override
    {
        if (!HasChanges())
            return nullptr;
        return std::make_unique<DocumentCommand>(m_edit->target, m_edit->info, m_edit->before, m_edit->applied);
    }

private:
    std::shared_ptr<Detail::EditState> m_edit;
};

UndoCommandInfo Info(const SourcePropertyState& state, std::string label)
{
    UndoCommandInfo info;
    info.label = std::move(label);
    info.sourceModule = "Property document";
    info.scopes = {state.scope};
    info.affected = {state.id};
    return info;
}
} // namespace

SourcePropertyDocument::SourcePropertyDocument(EditorUndoService* undo)
    : m_undo(undo)
{
    New({});
}
SourcePropertyDocument::~SourcePropertyDocument()
{
    (void)EndEdit(false);
    if (m_undo && m_state)
        m_undo->InvalidateScope(m_state->scope, UndoInvalidationReason::ScopeClosed);
}

void SourcePropertyDocument::Replace(std::string asset, std::filesystem::path path)
{
    (void)EndEdit(false);
    if (m_undo && m_state)
        m_undo->InvalidateScope(m_state->scope, UndoInvalidationReason::Reloaded);
    m_state = std::make_shared<SourcePropertyState>();
    m_state->id = NLS::Guid::New().ToString();
    m_state->path = std::move(path);
    m_state->source = std::move(asset);
    m_state->savedSource = m_state->path.empty() ? std::string{} : m_state->source;
    static std::atomic<uint64_t> generation{1};
    m_state->scope = {UndoScopeKind::Asset, "material-source:" + m_state->id, generation.fetch_add(1)};
    if (m_undo && !m_state->path.empty())
        m_undo->MarkSaved(m_state->scope, m_state->source);
    m_error.clear();
}

void SourcePropertyDocument::New(std::string source)
{
    Replace(std::move(source), {});
}

bool SourcePropertyDocument::Load(const std::filesystem::path& path,
    const std::function<bool(std::string_view, std::string&)>& validate)
{
    std::string asset;
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        m_error = "Cannot open asset source: " + path.string();
        return false;
    }
    asset.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    if (validate && !validate(asset, m_error))
        return false;
    auto diskHash = HashSource(asset);
    Replace(std::move(asset), path);
    m_state->savedFileHash = std::move(diskHash);
    return true;
}

bool SourcePropertyDocument::Save(const std::filesystem::path& path)
{
    if (!EndEdit())
        return false;
    const auto destination = path.empty() ? m_state->path : path;
    if (destination.empty())
    {
        m_error = "Select a destination for the asset source";
        return false;
    }
    const auto exists = NLS::Core::FilesystemQuery::Exists(destination).value;
    if ((destination == m_state->path && (!exists || HashFile(destination) != m_state->savedFileHash)) ||
        (destination != m_state->path && exists))
    {
        m_error = "Asset source changed outside the editor";
        return false;
    }
    if (!NLS::Render::WriteShaderArtifactTextAtomic(destination.generic_string(), m_state->source, &m_error))
        return false;
    m_state->path = destination;
    m_state->savedSource = m_state->source;
    m_state->savedFileHash = HashSource(m_state->source);
    if (m_undo)
        m_undo->MarkSaved(m_state->scope, m_state->source);
    return true;
}

bool SourcePropertyDocument::Apply(std::string candidate, std::string label)
{
    if (IsEditing())
        return PreviewEdit(std::move(candidate));
    m_error.clear();
    if (candidate == m_state->source)
        return true;
    if (!m_undo)
        return Restore(*m_state, candidate).state == UndoStartState::Completed;
    const auto result = m_undo->Execute(
        std::make_unique<DocumentCommand>(m_state, Info(*m_state, std::move(label)), m_state->source, std::move(candidate)));
    m_error = result.message;
    return result.Succeeded();
}

bool SourcePropertyDocument::BeginEdit(std::string label)
{
    if (IsEditing())
        return true;
    auto edit = std::make_shared<Detail::EditState>();
    edit->target = m_state;
    edit->info = Info(*m_state, std::move(label));
    edit->before = edit->applied = edit->desired = m_state->source;
    if (m_undo)
    {
        UndoEditDesc desc;
        desc.info = edit->info;
        desc.edit = std::make_unique<DocumentEdit>(edit);
        const auto result = m_undo->BeginEditSession(std::move(desc));
        if (!result.result.Succeeded())
        {
            m_error = result.result.message;
            return false;
        }
        m_session = result.session;
    }
    m_edit = std::move(edit);
    return true;
}

bool SourcePropertyDocument::PreviewEdit(std::string candidate)
{
    if (!m_edit)
        return false;
    m_edit->desired = std::move(candidate);
    m_error.clear();
    if (m_undo)
    {
        const auto result = m_undo->PreviewEditSession(*m_session);
        m_error = result.message;
        return result.Succeeded();
    }
    const auto result = Restore(*m_state, m_edit->desired);
    m_edit->applied = m_edit->desired;
    return result.state == UndoStartState::Completed;
}

bool SourcePropertyDocument::EndEdit(bool commit)
{
    if (!m_edit)
        return true;
    bool succeeded = true;
    if (m_undo && m_session && m_undo->IsEditSessionActive(*m_session))
    {
        const auto result = commit ? m_undo->CommitEditSession(*m_session) : m_undo->CancelEditSession(*m_session);
        succeeded = result.Succeeded();
        m_error = result.message;
    }
    else if (!m_undo && !commit)
        succeeded = Restore(*m_state, m_edit->before).state == UndoStartState::Completed;
    if (!succeeded)
        return false;
    m_edit.reset();
    m_session.reset();
    return succeeded;
}
} // namespace NLS::Editor

namespace NLS::Editor
{
void SourcePropertyDocument::MarkSaved()
{
    m_state->savedSource = m_state->source;
    if (m_undo)
        m_undo->MarkSaved(m_state->scope, m_state->source);
}
} // namespace NLS::Editor
