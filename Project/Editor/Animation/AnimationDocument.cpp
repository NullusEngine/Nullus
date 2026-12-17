#include "AnimationDocument.h"
#include "Core/Filesystem/FileSystemQuery.h"
#include <Assets/AssetMeta.h>
#include <atomic>
#include <fstream>

namespace NLS::Editor
{
std::string Serialize(const Asset& asset){return std::visit([](const auto& value){return AnimationCompiler::Serialize(*value);},asset);}
template<class T>
bool ReadAsset(std::string_view text,Asset& asset,std::string& error)
{
    auto value=std::make_unique<T>();
    if(!AnimationCompiler::Deserialize(text,*value,error))return false;
    asset=std::move(value);return true;
}
bool Deserialize(const std::filesystem::path& path,std::string_view text,Asset& asset,std::string& error)
{
    const auto extension=path.extension().string();
    if(extension==".animgraph")return ReadAsset<Animation::GraphAsset>(text,asset,error);
    if(extension==".animclip")return ReadAsset<Animation::ClipAsset>(text,asset,error);
    if(extension==".blendspace")return ReadAsset<Animation::BlendSpaceAsset>(text,asset,error);
    if(extension==".bonemask")return ReadAsset<Animation::BoneMaskAsset>(text,asset,error);
    error="Unsupported animation document type";return false;
}
bool AnimationDocumentState::Restore(const std::string& text,std::string& error)
{
    const bool restored=std::visit([&](auto& value){return value&&AnimationCompiler::Deserialize(text,*value,error);},asset);
    if(!restored){if(error.empty())error="Animation document has no asset";return false;}
    source=text;++revision;return true;
}
namespace
{
UndoStartResult RestoreState(AnimationDocumentState& state,const std::string& source)
{
    std::string error;
    if(!state.Restore(source,error))return UndoStartResult::Failed(error);
    return UndoStartResult::Completed();
}
class Command final:public IEditorUndoCommand
{
public:
    std::weak_ptr<AnimationDocumentState> state;UndoCommandInfo info;std::string before,after;
    UndoCommandInfo GetInfo()const override{return info;}
    UndoValidationResult Validate(UndoDirection direction,const UndoExecutionContext&)const override
    {
        auto target=state.lock();if(!target||target->scope!=info.scopes[0])return UndoValidationResult::Stale("Animation document was closed or reloaded");
        if(target->source!=(direction==UndoDirection::Undo?after:before))return UndoValidationResult::Conflict("Animation document changed outside this command");return UndoValidationResult::Ready();
    }
    UndoStartResult Apply(UndoDirection direction,const UndoExecutionContext&,UndoCompletion)override
    {auto target=state.lock();return target?RestoreState(*target,direction==UndoDirection::Undo?before:after):UndoStartResult::Failed("Animation document is closed");}
    bool TryMergeFrom(const IEditorUndoCommand& other)override
    {const auto* command=dynamic_cast<const Command*>(&other);if(!command||command->info.scopes!=info.scopes||after!=command->before)return false;after=command->after;info.estimatedBytes=before.size()+after.size();return true;}
};
}
AnimationDocument::AnimationDocument(EditorUndoService* undo):m_undo(undo){New(AnimationCompiler::CreateGraph(),"Untitled.animgraph");}
AnimationDocument::~AnimationDocument()=default;
void AnimationDocument::New(Asset asset,std::filesystem::path path)
{
    if(!std::visit([](const auto& value){return bool(value);},asset)){m_error="Animation document has no asset";return;}
    static std::atomic<uint64_t> generation{1};m_state=std::make_shared<AnimationDocumentState>();m_state->asset=std::move(asset);m_state->path=std::move(path);
    m_state->source=Serialize(m_state->asset);m_state->scope={UndoScopeKind::Asset,"animation:"+std::visit([](const auto& v){return v->id;},m_state->asset),generation.fetch_add(1)};m_error.clear();
}
bool AnimationDocument::Load(const std::filesystem::path& path)
{
    std::ifstream file(path);if(!file){m_error="Cannot read animation source";return false;}const std::string source{std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>()};
    Asset asset;if(!Deserialize(path,source,asset,m_error))return false;New(std::move(asset),path);m_state->saved=m_state->source;if(m_undo)m_undo->MarkSaved(m_state->scope,m_state->source);return true;
}
bool AnimationDocument::Save(const std::filesystem::path& path)
{
    const auto destination=path.empty()?m_state->path:path;if(destination.empty()){m_error="Select an animation destination";return false;}
    std::ofstream file(destination,std::ios::binary|std::ios::trunc);if(!file||!file.write(m_state->source.data(),m_state->source.size())){m_error="Cannot save animation source";return false;}file.close();
    if(!NLS::Core::FilesystemQuery::Exists(Core::GetAssetMetaPath(destination)).value&&!Core::AssetMeta::CreateForAsset(destination).Save(Core::GetAssetMetaPath(destination))){m_error="Cannot create animation metadata";return false;}
    m_state->path=destination;m_state->saved=m_state->source;if(m_undo)m_undo->MarkSaved(m_state->scope,m_state->source);return true;
}
bool AnimationDocument::Clone(Asset& asset)
{
    return Deserialize(m_state->path,m_state->source,asset,m_error);
}
bool AnimationDocument::Edit(Asset asset,std::string label)
{
    if(asset.index()!=m_state->asset.index()||!std::visit([](const auto& value){return bool(value);},asset))
    {m_error="Animation edit has an incompatible asset type";return false;}
    const auto source=Serialize(asset);if(source==m_state->source)return true;
    if(!m_undo)return Restore(source);
    auto command=std::make_unique<Command>();command->state=m_state;command->before=m_state->source;command->after=source;
    command->info.label=std::move(label);command->info.sourceModule="Animation";command->info.scopes={m_state->scope};command->info.estimatedBytes=command->before.size()+source.size();
    command->info.allowMerge=true;command->info.mergeKey="animation:"+m_state->scope.stableKey;
    const auto result=m_undo->Execute(std::move(command));m_error=result.message;return result.state==UndoRequestState::Completed;
}
bool AnimationDocument::Restore(std::string source){const auto result=RestoreState(*m_state,source);m_error=result.message;return result.state==UndoStartState::Completed;}
void AnimationDocument::MarkApplied(std::string snapshot){m_state->snapshot=std::move(snapshot);m_state->applied=m_state->source;}
}
