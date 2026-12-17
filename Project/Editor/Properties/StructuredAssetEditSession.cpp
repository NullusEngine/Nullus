#include "Properties/StructuredAssetEditSession.h"

#include "Assets/AssetTypeRegistry.h"
#include "Reflection/TypeCreator.h"

namespace NLS::Editor
{
namespace
{
bool ReadDefinition(meta::Variant& value, std::string_view source,
    const Core::AssetDefinitionReadOptions& options, std::string& error)
{
    std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
    auto sourceOptions = options;
    sourceOptions.expectedAssetId = {};
    if (Core::AssetDefinitionSerializer::Deserialize(value, source, sourceOptions, diagnostics))
        return true;
    error = diagnostics.empty() ? "Cannot read the asset definition." : diagnostics.front().message;
    return false;
}
}

bool StructuredAssetEditSession::Load(const std::filesystem::path& path)
{
    const auto meta = Core::AssetMeta::Load(Core::GetAssetMetaPath(path));
    const auto* descriptor = meta ? Core::FindAssetTypeDescriptor(meta->assetTypeId.View()) : nullptr;
    if (!descriptor || !descriptor->SupportsDefinitionEditing())
    {
        m_error = "The source asset has no registered reflected definition.";
        return false;
    }
    const auto& definition = *descriptor->definition;
    const auto type = NLS::meta::ResolveTypeByKey(definition.definitionTypeKey, false);
    if (!type.IsValid())
    {
        m_error = "The asset definition type is unavailable.";
        return false;
    }
    auto working = NLS::meta::TypeCreator::CreateInstance(type);
    Core::AssetDefinitionReadOptions options {
        descriptor->Id(), meta->id, definition.schemaId, definition.schemaVersion};
    options.allowLegacyValue = descriptor->Has(Core::AssetTypeCapability::EditableDefinition);
    if (!m_source.Load(path, [&](std::string_view source, std::string& error)
        { return ReadDefinition(working.Value(), source, options, error); }))
    {
        m_error = m_source.Error();
        return false;
    }
    m_working = std::move(working);
    m_definitionType = definition.definitionTypeKey;
    m_readOptions = options;
    m_revision = m_source.Revision();
    m_error.clear();
    return true;
}

bool StructuredAssetEditSession::Synchronize()
{
    if (m_revision == m_source.Revision())
        return true;

    const auto type = meta::ResolveTypeByKey(m_definitionType, false);
    auto working = meta::TypeCreator::CreateInstance(type);
    if (!ReadDefinition(working.Value(), m_source.Asset(), m_readOptions, m_error))
        return false;
    m_working = std::move(working);
    m_revision = m_source.Revision();
    return true;
}

bool StructuredAssetEditSession::RecordEdit(bool changed, bool completed, bool canceled)
{
    if (canceled)
    {
        if (!m_source.EndEdit(false))
        {
            m_error = m_source.Error();
            return false;
        }
        m_revision = 0;
        return Synchronize();
    }
    if (changed)
    {
        const Core::AssetDefinitionWriteOptions options {m_readOptions.expectedAssetTypeId,
            m_readOptions.expectedAssetId, m_readOptions.expectedSchemaId, m_readOptions.expectedSchemaVersion};
        std::string source;
        std::vector<Core::AssetDefinitionDiagnostic> diagnostics;
        if (!Core::AssetDefinitionSerializer::Serialize(m_working.Value(), options, source, diagnostics))
        {
            m_error = diagnostics.empty() ? "Cannot serialize the asset definition." : diagnostics.front().message;
            m_revision = 0;
            return false;
        }
        if (!m_source.BeginEdit("Edit Asset") || !m_source.PreviewEdit(std::move(source)))
        {
            m_error = m_source.Error();
            m_revision = 0;
            return false;
        }
        m_revision = m_source.Revision();
        m_error.clear();
    }
    if (!completed || m_source.EndEdit())
        return true;
    m_error = m_source.Error();
    return false;
}

bool StructuredAssetEditSession::Save()
{
    const auto meta = Core::AssetMeta::Load(Core::GetAssetMetaPath(Path()));
    if (!meta || meta->id != m_readOptions.expectedAssetId ||
        meta->assetTypeId != m_readOptions.expectedAssetTypeId)
    {
        m_error = "Asset metadata changed outside the editor.";
        return false;
    }
    if (!m_source.Save())
    {
        m_error = m_source.Error();
        return false;
    }
    m_error.clear();
    return true;
}
}
