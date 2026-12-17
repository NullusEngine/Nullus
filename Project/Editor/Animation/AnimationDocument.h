#pragma once
#include <AnimationCompiler/AnimationCompiler.h>
#include "Undo/EditorUndoService.h"
#include <memory>
#include <utility>
#include <variant>

namespace NLS::Editor
{
using Asset=std::variant<std::unique_ptr<Animation::GraphAsset>,std::unique_ptr<Animation::ClipAsset>,
    std::unique_ptr<Animation::BlendSpaceAsset>,std::unique_ptr<Animation::BoneMaskAsset>>;

template<class T>
T* GetAnimationAsset(Asset& asset)
{
    const auto* value=std::get_if<std::unique_ptr<T>>(&asset);
    return value ? value->get() : nullptr;
}

template<class T>
const T* GetAnimationAsset(const Asset& asset)
{
    const auto* value=std::get_if<std::unique_ptr<T>>(&asset);
    return value ? value->get() : nullptr;
}
struct AnimationDocumentState
{
    std::filesystem::path path;
    std::string source,saved,applied,snapshot;
    UndoScopeId scope;
    uint64_t revision=1;
    bool Restore(const std::string& source,std::string& error);
private:
    Asset asset;
    friend class AnimationDocument;
};
class AnimationDocument
{
public:
    explicit AnimationDocument(EditorUndoService* undo=nullptr);
    ~AnimationDocument();
    void New(Asset asset,std::filesystem::path path={});
    bool Load(const std::filesystem::path& path);
    bool Save(const std::filesystem::path& path={});
    bool Clone(Asset& asset);
    bool Edit(Asset asset,std::string label);
    bool Restore(std::string source);
    void MarkApplied(std::string snapshot);
    template<class T>
    const T* Get()const{return GetAnimationAsset<T>(std::as_const(m_state->asset));}
    template<class F>
    decltype(auto) Visit(F&& visitor)const
    {
        return std::visit([&](const auto& value)->decltype(auto){return visitor(std::as_const(*value));},m_state->asset);
    }
    const AnimationDocumentState& State()const{return *m_state;}
    const std::string& Error()const{return m_error;}
private:
    EditorUndoService* m_undo;
    std::shared_ptr<AnimationDocumentState> m_state;
    std::string m_error;
};
std::string Serialize(const Asset& asset);
bool Deserialize(const std::filesystem::path& path,std::string_view source,Asset& asset,std::string& error);
}
