#pragma once

#include "Properties/SourcePropertyDocument.h"
#include "Serialize/AssetDefinitionSerializer.h"
#include "Reflection/TypeCreator.h"

namespace NLS::Editor
{
class StructuredAssetEditSession
{
public:
    explicit StructuredAssetEditSession(EditorUndoService* undo) : m_source(undo) {}

    bool Load(const std::filesystem::path& path);
    bool Synchronize();
    bool RecordEdit(bool changed, bool completed, bool canceled);
    bool Save();

    meta::Variant& Working() { return m_working.Value(); }
    const std::filesystem::path& Path() const { return m_source.Path(); }
    bool IsDirty() const { return m_source.IsDirty(); }
    const std::string& Error() const { return m_error; }

private:
    SourcePropertyDocument m_source;
    meta::TypeCreator::Instance m_working;
    meta::TypeKey m_definitionType = meta::InvalidTypeKey;
    Core::AssetDefinitionReadOptions m_readOptions;
    uint64_t m_revision = 0;
    std::string m_error;
};
}
