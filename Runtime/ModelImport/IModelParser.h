#pragma once
#include "ModelImportDef.h"
#include <ModelData/ModelFormats.h>
#include <ModelData/ImportedScene.h>
#include <ModelData/ModelGeometry.h>
#include <Rendering/Resources/Parsers/EModelParserFlags.h>
#include <Assets/AssetMeta.h>
#include <atomic>
#include <filesystem>
#include <map>
#include <optional>
#include <span>

namespace NLS::Render
{
/// @brief Controls which source streams need decoding.
enum class ModelReadPurpose
{
    Scene,
    Metadata,
    BakedMesh
};

/// @brief Inputs borrowed for a synchronous CPU read.
struct ModelReadRequest
{
    std::filesystem::path source;
    Core::AssetId assetId;
    std::string sceneKey;
    SceneImportSettings settings;
    ModelReadPurpose purpose = ModelReadPurpose::Scene;
    std::optional<std::span<const uint8_t>> bytes;
    const std::atomic_bool* cancel = nullptr;
    EModelParserFlags flags = EModelParserFlags::TRIANGULATE;
    std::shared_ptr<const Animation::Skeleton> targetSkeleton;
    /// Project-local cache for the frozen, pre-identity document. Empty disables storage.
    std::filesystem::path cacheDirectory;
    std::string sourceHash;
    uint32_t importerVersion = 0;
    /// Limit for shared CPU document indices and immutable data chunks in this project.
    uint64_t cacheBudgetBytes = uint64_t{8} << 30;
};

/// @brief A single import attempt owns both hierarchy and primitive streams.
struct ModelDocument
{
    ImportedScene scene;
    std::vector<ParsedMeshData> geometry;
    std::vector<std::string> materials;
    std::vector<std::string> externalFiles;
    /// Content hashes of decoded sidecars. An empty value denotes a missing candidate.
    std::map<std::string, std::string> readInputs;
};

/// @brief Failure classification for explicit backend selection.
enum class ModelReadStatus
{
    Ready,
    Unavailable,
    Unsupported,
    Cancelled,
    Invalid
};

/// @brief Failed reads expose diagnostics only, never partial geometry.
struct ModelReadResult
{
    ModelReadStatus status = ModelReadStatus::Invalid;
    std::optional<ModelDocument> document;
    std::string reader;
    std::string error;
    std::vector<ImportedSceneDiagnostic> diagnostics;
    bool reusedDocument = false;

    /// @brief Report a failed attempt without publishing a partial document.
    /// @param status Reason for failure.
    /// @param code Diagnostic identifier.
    /// @param message Explanation of the failed read.
    /// @return Failed result with one diagnostic.
    static ModelReadResult Failure(ModelReadStatus status, std::string code, std::string message)
    {
        ModelReadResult result;
        result.status = status;
        result.error = message;
        result.diagnostics.push_back({std::move(code), std::move(message)});
        return result;
    }
};

/// @brief Stateless source decoder. Each invocation owns its SDK objects.
class IModelParser
{
public:
    virtual ~IModelParser() = default;
    /// @brief Decode all requested data in one pass.
    /// @param request Frozen input and import settings.
    /// @return Owned result or diagnostic.
    virtual ModelReadResult Read(const ModelReadRequest& request) = 0;
};

/// @brief Derive the animation options for the selected backend.
/// @param request Import settings and source identity.
/// @return Animation policy for the current read.
NLS_MODEL_IMPORT_API Animation::ImportSettings AnimationSettingsForModel(const ModelReadRequest& request);

/// @brief Read source settings from a model sidecar.
/// @param settings Model importer options.
/// @return Typed options shared by all readers.
NLS_MODEL_IMPORT_API SceneImportSettings ReadSceneImportSettings(const std::map<std::string, std::string>& settings);

/// @brief Resolve a supported model extension, ignoring case.
/// @param source Source asset path.
/// @return Format family, empty for an unregistered suffix.
NLS_MODEL_IMPORT_API std::optional<SceneModelSourceFormat> ModelFormatForPath(const std::filesystem::path& source);

/// @brief Decode a model using the declared reader for its format.
/// @param request Source identity, settings and optional in-memory bytes.
/// @return A scene with matching geometry and dependencies, or a failure.
NLS_MODEL_IMPORT_API ModelReadResult ReadModelSource(const ModelReadRequest& request);

/// @brief Read only the metadata from a glTF JSON or GLB container.
/// @param bytes Source contents.
/// @param sourceAssetId Identity used to derive object keys.
/// @param sceneKey Name of the document.
/// @param settings Import filter.
/// @return Source records or diagnostics, without resolving external buffers.
NLS_MODEL_IMPORT_API ImportedScene ReadModelMetadata(std::span<const uint8_t> bytes, Core::AssetId sourceAssetId,
                                                     std::string sceneKey, const SceneImportSettings& settings = {});

/// @brief Interpret a textual glTF document through the same metadata decoder.
/// @param json Source text borrowed for this call.
/// @param sourceAssetId Source identity.
/// @param sceneKey Document name.
/// @param settings Import filter.
/// @return Parsed metadata and diagnostics.
inline ImportedScene ReadModelMetadata(std::string_view json, Core::AssetId sourceAssetId,
                                       std::string sceneKey, const SceneImportSettings& settings = {})
{
    return ReadModelMetadata(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(json.data()), json.size()), sourceAssetId, std::move(sceneKey), settings);
}
} // namespace NLS::Render
