#pragma once
#include <Core/CoreDef.h>
#include "Assets/Asset.h"
#include <Input/InputAction.h>
#include <Reflection/Macros.h>
#include "Inputs/InputSerialization.generated.h"
#include <filesystem>
#include <span>

namespace NLS::Core
{
class AssetId;
struct AssetTypeId;
struct ArtifactPayload;

STRUCT(InputActionsDefinition) : BuiltinAsset<AssetType::InputActions, 2u, true>
{
    GENERATED_BODY()
    PROPERTY() Input::InputDefinition data;
    // Produced during validation and shared by users of this artifact version.
    std::shared_ptr<const Input::CompiledInput> compiledInput;
    NLS_CORE_API void Transfer(ObjectArchive& archive) override;
};

STRUCT(InputProfileDefinition) : BuiltinAsset<AssetType::InputProfile, 2u, true>
{
    GENERATED_BODY()
    PROPERTY() Input::InputProfile data;
    NLS_CORE_API void Transfer(ObjectArchive& archive) override;
};

// JSON and filesystem work stays above NLS_Input. Parsing is transactional:
// malformed data never partially replaces a live definition or profile.
NLS_CORE_API bool ParseInputDefinition(std::string_view text, Input::InputDefinition& result, std::vector<std::string>& diagnostics);
NLS_CORE_API std::string SerializeInputDefinition(const Input::InputDefinition& definition);
NLS_CORE_API bool ParseInputProfile(std::string_view text, Input::InputProfile& result, std::vector<std::string>& diagnostics);
NLS_CORE_API std::string SerializeInputProfile(const Input::InputProfile& profile);
NLS_CORE_API bool LoadInputDefinition(const std::filesystem::path& path, Input::InputDefinition& result, std::vector<std::string>& diagnostics);
NLS_CORE_API bool LoadInputProfile(const std::filesystem::path& path, Input::InputProfile& result, std::vector<std::string>& diagnostics);
NLS_CORE_API bool SaveInputProfile(const std::filesystem::path& path, const Input::InputProfile& profile, std::string& error);
NLS_CORE_API bool SaveInputDefinition(const std::filesystem::path& path, const Input::InputDefinition& definition, std::string& error);
NLS_CORE_API bool CompileInputActionsAsset(
    std::string_view source,
    const AssetId& assetId,
    const AssetTypeId& assetTypeId,
    std::string_view schemaId,
    uint32_t schemaVersion,
    ArtifactPayload& artifact,
    std::string& error);
NLS_CORE_API bool CompileInputProfileAsset(
    std::string_view source,
    const AssetId& assetId,
    const AssetTypeId& assetTypeId,
    std::string_view schemaId,
    uint32_t schemaVersion,
    ArtifactPayload& artifact,
    std::string& error);
}
