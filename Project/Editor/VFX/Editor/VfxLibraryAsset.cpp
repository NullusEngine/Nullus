#include "VfxLibraryDocument.h"
#include <fstream>
#include <utility>

namespace NLS::Editor
{
namespace author = NLS::VFX;
void LibraryAsset::CopyAuthoringStateFrom(const LibraryAsset& source)
{
    if (this == &source) return;
    LibraryAsset candidate;
    candidate.kind = source.kind;
    candidate.script.CopyAuthoringStateFrom(source.script);
    candidate.emitter.CopyAuthoringStateFrom(source.emitter);
    SwapAuthoringState(candidate);
}
void LibraryAsset::SwapAuthoringState(LibraryAsset& other) noexcept
{
    if (this == &other) return;
    std::swap(kind,other.kind);
    script.SwapAuthoringState(other.script);
    emitter.SwapAuthoringState(other.emitter);
}
std::unique_ptr<LibraryAsset> CreateLibraryAsset(author::AssetKind kind,std::string name)
{
    auto result = std::make_unique<LibraryAsset>(); result->kind = kind;
    if (kind == author::AssetKind::Emitter) { auto source = author::CreateEmitterSource(std::move(name)); result->emitter.SwapAuthoringState(*source); }
    else { auto source = author::CreateScript(kind,std::move(name)); result->script.SwapAuthoringState(*source); }
    return result;
}
std::string SerializeLibraryAsset(const LibraryAsset& asset)
{ return asset.kind == author::AssetKind::Emitter ? author::SerializeEmitterSource(asset.emitter) : author::SerializeScript(asset.script); }
bool DeserializeLibraryAsset(std::string_view source,LibraryAsset& asset,std::string& error)
{
    try
    {
        LibraryAsset candidate;
        author::AssetKind sourceKind;
        if (!author::TryGetSourceAssetKind(source, sourceKind, error))
            return false;
        switch (sourceKind)
        {
        case author::AssetKind::Emitter:
            candidate.kind = sourceKind;
            if (!author::DeserializeEmitterSource(source, candidate.emitter, error)) return false;
            break;
        case author::AssetKind::Module:
        case author::AssetKind::Function:
        case author::AssetKind::DynamicInput:
            if (!author::DeserializeScript(source, candidate.script, error)) return false;
            candidate.kind = candidate.script.kind;
            break;
        default:
            error = "VFX Library Editor does not support this asset kind.";
            return false;
        }
        asset.SwapAuthoringState(candidate); return true;
    }
    catch (const std::exception& exception) { error = exception.what(); return false; }
}
bool LoadLibraryAsset(const std::filesystem::path& path,LibraryAsset& asset,std::string& error)
{
    std::ifstream file(path,std::ios::binary|std::ios::ate); const auto size = file ? file.tellg() : std::streampos(-1);
    if (size < 0 || size > 64u*1024u*1024u) { error = "Cannot read VFX library asset or file exceeds 64 MiB"; return false; }
    std::string source(static_cast<size_t>(size),'\0'); file.seekg(0); file.read(source.data(),static_cast<std::streamsize>(source.size()));
    if (!file) { error = "Cannot read complete VFX library asset"; return false; }
    return DeserializeLibraryAsset(source,asset,error);
}
bool SaveLibraryAsset(const std::filesystem::path& path,const LibraryAsset& asset,std::string& error)
{ return asset.kind == author::AssetKind::Emitter ? author::SaveEmitterSource(path,asset.emitter,error) : author::SaveScript(path,asset.script,error); }
}
