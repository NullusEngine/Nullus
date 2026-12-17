#include "Materials/MaterialDocument.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include <fstream>
#include "Assets/SerializedFile.h"
#include "Assets/AssetMeta.h"

#include <Guid.h>

namespace NLS::Editor
{
namespace Detail
{
struct EditState
{
    std::weak_ptr<Detail::MaterialDocumentState> target;
    UndoCommandInfo info;
    std::string before;
    std::string desired;
    std::string applied;
};
}

namespace
{
// The Undo sub-namespace was flattened into NLS::Editor; the qualifier is gone, the types are the same.

std::string FileHash(const std::filesystem::path& path)
{
    std::ifstream file(path,std::ios::binary);
    if (!file) return {};
    const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>()};
    return NLS::Core::ComputeSerializedFilePayloadHash(bytes);
}

bool Deserialize(std::string_view source,NLS::Render::MaterialAsset& asset,std::string& error)
{
    auto candidate=NLS::Render::DeserializeMaterialAsset(source,error);
    if (!candidate) return false;
    asset.CopyAuthoringStateFrom(*candidate);
    return true;
}


UndoValidationResult ValidateState(const std::weak_ptr<Detail::MaterialDocumentState>& target, const UndoScopeId& scope,
    const std::string& expected)
{
    const auto state = target.lock();
    if (!state || state->scope != scope) return UndoValidationResult::Stale("Material document was closed or replaced");
    if (state->source != expected) return UndoValidationResult::Conflict("Material document changed outside this edit");
    return UndoValidationResult::Ready();
}

UndoStartResult Restore(Detail::MaterialDocumentState& state, const std::string& source)
{
    std::string error;
    if (!Deserialize(source,state.asset,error)) return UndoStartResult::Failed(error);
    state.source = source;
    ++state.revision;
    return UndoStartResult::Completed();
}

class DocumentCommand final : public IEditorUndoCommand
{
public:
    DocumentCommand(std::weak_ptr<Detail::MaterialDocumentState> target, UndoCommandInfo info, std::string before, std::string after)
        : m_target(std::move(target)),m_info(std::move(info)),m_before(std::move(before)),m_after(std::move(after))
    { m_info.estimatedBytes = m_before.size()+m_after.size(); }

    UndoCommandInfo GetInfo() const override { return m_info; }
    UndoValidationResult Validate(UndoDirection direction, const UndoExecutionContext&) const override
    {
        const auto state = m_target.lock();
        // RecordApplied validates a continuous edit in the already-previewed state.
        if (direction == UndoDirection::Redo && state && state->scope == m_info.scopes[0] && state->source == m_after)
            return UndoValidationResult::Ready();
        return ValidateState(m_target,m_info.scopes[0],direction == UndoDirection::Undo ? m_after : m_before);
    }
    UndoStartResult Apply(UndoDirection direction, const UndoExecutionContext&, UndoCompletion) override
    {
        const auto state = m_target.lock();
        if (!state) return UndoStartResult::Failed("Material document is closed");
        return Restore(*state,direction == UndoDirection::Undo ? m_before : m_after);
    }
    bool TryMergeFrom(const IEditorUndoCommand&) override { return false; }

private:
    std::weak_ptr<Detail::MaterialDocumentState> m_target;
    UndoCommandInfo m_info;
    std::string m_before;
    std::string m_after;
};

class DocumentEdit final : public IEditorUndoEdit
{
public:
    explicit DocumentEdit(std::shared_ptr<Detail::EditState> edit) : m_edit(std::move(edit)) {}
    UndoValidationResult Validate(const UndoExecutionContext&) const override
    { return ValidateState(m_edit->target,m_edit->info.scopes[0],m_edit->applied); }
    UndoStartResult Preview(const UndoExecutionContext&, UndoCompletion) override
    {
        const auto state = m_edit->target.lock();
        if (!state) return UndoStartResult::Failed("Material document is closed");
        const auto result = Restore(*state,m_edit->desired);
        if (result.state == UndoStartState::Completed) m_edit->applied = m_edit->desired;
        return result;
    }
    UndoStartResult Cancel(const UndoExecutionContext&, UndoCompletion) override
    {
        const auto state = m_edit->target.lock();
        if (!state) return UndoStartResult::Failed("Material document is closed");
        const auto result = Restore(*state,m_edit->before);
        if (result.state == UndoStartState::Completed) m_edit->applied = m_edit->before;
        return result;
    }
    bool HasChanges() const override { return m_edit->before != m_edit->applied; }
    UndoCommandPtr BuildCommand() override
    {
        if (!HasChanges()) return nullptr;
        return std::make_unique<DocumentCommand>(m_edit->target,m_edit->info,m_edit->before,m_edit->applied);
    }
private:
    std::shared_ptr<Detail::EditState> m_edit;
};

UndoCommandInfo Info(const Detail::MaterialDocumentState& state, std::string label)
{
    UndoCommandInfo info;
    info.label = std::move(label);
    info.sourceModule = "Material";
    info.scopes = {state.scope};
    info.affected = {state.asset.identity.guid};
    return info;
}
}

MaterialDocument::MaterialDocument(EditorUndoService* undo) : m_undo(undo)
{
    NLS::Render::MaterialAsset asset;
    asset.shader.path="Assets/Engine/Shaders/ShaderLab/StandardPBR.shader";
    New(asset);
}
MaterialDocument::~MaterialDocument()
{
    (void)EndEdit(false);
}

void MaterialDocument::Replace(const NLS::Render::MaterialAsset& asset, std::filesystem::path path, bool ensureIdentity)
{
    auto next = std::make_shared<Detail::MaterialDocumentState>();
    next->asset.CopyAuthoringStateFrom(asset);
    if (ensureIdentity && next->asset.identity.guid.empty())
        next->asset.identity.guid = NLS::Guid::New().ToString();
    (void)EndEdit(false);
    if (m_undo && m_state) m_undo->InvalidateScope(m_state->scope,UndoInvalidationReason::Reloaded);
    m_state = std::move(next);
    m_state->path = std::move(path);
    m_state->source = NLS::Render::SerializeMaterialAsset(m_state->asset);
    m_state->savedSource = m_state->path.empty() ? std::string{} : m_state->source;
    static std::atomic<uint64_t> generation{1};
    m_state->scope = {UndoScopeKind::Asset,"material:"+m_state->asset.identity.guid,generation.fetch_add(1)};
    if (m_undo && !m_state->path.empty()) m_undo->MarkSaved(m_state->scope,m_state->source);
    m_error.clear();
}

void MaterialDocument::New(const NLS::Render::MaterialAsset& asset)
{
    Replace(asset,{},true);
}

bool MaterialDocument::Load(const std::filesystem::path& path)
{
    auto loaded = NLS::Render::LoadMaterialAsset(path, m_error);
    if (!loaded)
        return false;
    auto& asset = *loaded;
    const auto portable=path.generic_string();
    const auto assets=portable.rfind("/Assets/");
    asset.identity.path=assets==std::string::npos ? portable : portable.substr(assets+1);
    asset.identity.subAssetKey="material:main";
    if (const auto meta=NLS::Core::AssetMeta::Load(NLS::Core::GetAssetMetaPath(path)))
        asset.identity.guid=meta->id.ToString();
    if (asset.identity.guid.empty()) asset.identity.guid=NLS::Guid::NewDeterministic(path.generic_string()).ToString();
    Replace(asset,path);
    m_state->savedFileHash=FileHash(path);
    return true;
}

bool MaterialDocument::Save(const std::filesystem::path& path)
{
    if (!EndEdit()) return false;
    const auto destination = path.empty() ? m_state->path : path;
    if (destination.empty()) { m_error = "Select a destination for the material"; return false; }
    if (NLS::Core::FilesystemQuery::Exists(destination).value && (destination!=m_state->path || FileHash(destination)!=m_state->savedFileHash))
    { m_error="Material source changed outside the editor; reload or save to a new path"; return false; }
    const bool saveAs = !m_state->path.empty() && destination != m_state->path;
    NLS::Render::MaterialAsset asset;
    asset.CopyAuthoringStateFrom(m_state->asset);
    if (saveAs)
    {
        asset.identity.guid = NLS::Guid::New().ToString();
        const auto portable = destination.generic_string();
        const auto assets = portable.rfind("/Assets/");
        asset.identity.path = assets == std::string::npos ? portable : portable.substr(assets + 1);
    }
    if (!NLS::Render::SaveMaterialAsset(asset,destination,m_error)) return false;
    if (saveAs)
    {
        Replace(asset, destination);
        m_state->savedFileHash = FileHash(destination);
        return true;
    }
    m_state->path = destination;
    m_state->savedSource = m_state->source;
    m_state->savedFileHash=FileHash(destination);
    if (m_undo) m_undo->MarkSaved(m_state->scope,m_state->source);
    return true;
}

bool MaterialDocument::Apply(const NLS::Render::MaterialAsset& candidate, std::string label)
{
    if (IsEditing()) return PreviewEdit(candidate);
    const auto source = NLS::Render::SerializeMaterialAsset(candidate);
    if (source == m_state->source) return true;
    NLS::Render::MaterialAsset validated;
    if (!Deserialize(source,validated,m_error)) return false;
    if (!m_undo) return Restore(*m_state,source).state == UndoStartState::Completed;
    const auto result = m_undo->Execute(std::make_unique<DocumentCommand>(m_state,Info(*m_state,std::move(label)),m_state->source,source));
    m_error = result.message;
    return result.Succeeded();
}

bool MaterialDocument::BeginEdit(std::string label)
{
    if (IsEditing()) return true;
    auto edit = std::make_shared<Detail::EditState>();
    edit->target = m_state;
    edit->info = Info(*m_state,std::move(label));
    edit->before = edit->applied = edit->desired = m_state->source;
    if (m_undo)
    {
        UndoEditDesc desc;
        desc.info = edit->info;
        desc.edit = std::make_unique<DocumentEdit>(edit);
        const auto result = m_undo->BeginEditSession(std::move(desc));
        if (!result.result.Succeeded()) { m_error = result.result.message; return false; }
        m_session = result.session;
    }
    m_edit = std::move(edit);
    return true;
}

bool MaterialDocument::PreviewEdit(const NLS::Render::MaterialAsset& candidate)
{
    if (!m_edit) return false;
    const auto source = NLS::Render::SerializeMaterialAsset(candidate);
    NLS::Render::MaterialAsset validated;
    if (!Deserialize(source,validated,m_error)) return false;
    m_edit->desired = source;
    if (m_undo)
    {
        const auto result = m_undo->PreviewEditSession(*m_session);
        m_error = result.message;
        return result.Succeeded();
    }
    const auto result = Restore(*m_state,source);
    m_edit->applied = source;
    return result.state == UndoStartState::Completed;
}

bool MaterialDocument::EndEdit(bool commit)
{
    if (!m_edit) return true;
    bool succeeded = true;
    if (m_undo && m_session && m_undo->IsEditSessionActive(*m_session))
    {
        const auto result = commit ? m_undo->CommitEditSession(*m_session) : m_undo->CancelEditSession(*m_session);
        succeeded = result.Succeeded(); m_error = result.message;
    }
    else if (!m_undo && !commit) succeeded = Restore(*m_state,m_edit->before).state == UndoStartState::Completed;
    if (!succeeded) return false;
    m_edit.reset();
    m_session.reset();
    return succeeded;
}
}

namespace NLS::Editor
{
bool MaterialDocument::DiscardWorking()
{
    if (!EndEdit(false) || m_state->savedSource.empty()) return false;
    return Restore(*m_state,m_state->savedSource).state==UndoStartState::Completed;
}
void MaterialDocument::MarkApplied(std::string snapshotId,std::string source)
{
    m_state->appliedSnapshot=std::move(snapshotId);
    m_state->appliedSource=std::move(source);
}
bool MaterialDocument::SetWorkingFromExternal(const NLS::Render::MaterialAsset& asset)
{
    if (!asset.Validate(m_error)) return false;
    const auto source=NLS::Render::SerializeMaterialAsset(asset);
    if (source==m_state->source) return true;
    return Restore(*m_state,source).state==UndoStartState::Completed;
}
void MaterialDocument::SetUndoScope(UndoScopeId scope)
{
    if (scope==m_state->scope) return;
    if (m_undo) m_undo->InvalidateScope(m_state->scope,UndoInvalidationReason::Reloaded);
    m_state->scope=std::move(scope);
}
}
