#pragma once
#include <VFX/Authoring/VfxLibrary.h>
#include "Undo/EditorUndoService.h"
#include <memory>

namespace NLS::Editor
{
struct LibraryAsset
{
    NLS::VFX::AssetKind kind = NLS::VFX::AssetKind::Module;
    NLS::VFX::ScriptAsset script;
    NLS::VFX::EmitterSource emitter;
    void CopyAuthoringStateFrom(const LibraryAsset& source);
    void SwapAuthoringState(LibraryAsset& other) noexcept;
    const std::string& Id() const { return kind == NLS::VFX::AssetKind::Emitter ? emitter.id : script.id; }
    const std::string& Name() const { return kind == NLS::VFX::AssetKind::Emitter ? emitter.name : script.name; }
};
std::unique_ptr<LibraryAsset> CreateLibraryAsset(NLS::VFX::AssetKind kind,std::string name);
std::string SerializeLibraryAsset(const LibraryAsset& asset);
bool DeserializeLibraryAsset(std::string_view source,LibraryAsset& asset,std::string& error);
bool LoadLibraryAsset(const std::filesystem::path& path,LibraryAsset& asset,std::string& error);
bool SaveLibraryAsset(const std::filesystem::path& path,const LibraryAsset& asset,std::string& error);
namespace LibraryDetail
{
struct VfxLibraryDocumentState
{
    LibraryAsset asset;
    std::filesystem::path path;
    std::string source,savedSource;
    UndoScopeId scope;
    uint64_t revision = 1;
    bool readOnly = false;
};
struct EditState;
}
class VfxLibraryDocument final
{
public:
    explicit VfxLibraryDocument(EditorUndoService* undo = nullptr);
    ~VfxLibraryDocument();
    VfxLibraryDocument(const VfxLibraryDocument&) = delete;
    VfxLibraryDocument& operator=(const VfxLibraryDocument&) = delete;
    void New(NLS::VFX::AssetKind kind,std::string name = "VFX Script");
    bool Load(const std::filesystem::path& path,bool readOnly = false);
    bool Save(const std::filesystem::path& path = {});
    bool Apply(const LibraryAsset& asset,std::string label);
    bool BeginEdit(std::string label);
    bool PreviewEdit(const LibraryAsset& asset);
    bool EndEdit(bool commit = true);
    const LibraryAsset& Asset() const { return m_state->asset; }
    const std::filesystem::path& Path() const { return m_state->path; }
    bool IsReadOnly() const { return m_state->readOnly; }
    const std::string& Error() const { return m_error; }
    bool IsDirty() const { return m_state->source != m_state->savedSource; }
    bool IsEditing() const { return m_edit != nullptr; }
    uint64_t Revision() const { return m_state->revision; }
    std::weak_ptr<const void> Lifetime() const { return m_state; }
private:
    void Replace(const LibraryAsset& asset,std::filesystem::path path);
    EditorUndoService* m_undo = nullptr;
    std::shared_ptr<LibraryDetail::VfxLibraryDocumentState> m_state;
    std::shared_ptr<LibraryDetail::EditState> m_edit;
    std::optional<UndoEditSession> m_session;
    std::string m_error;
};
}
