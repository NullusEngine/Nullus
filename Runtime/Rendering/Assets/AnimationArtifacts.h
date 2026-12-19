#pragma once
#include <ModelData/ImportedScene.h>
#include "RenderDef.h"
#include <filesystem>
#include <Assets/ImportedAssetDB.h>

namespace NLS::Render
{
/**
 * @brief Resolve animation bindings in the same catalog view as model cooking.
 * @param source Source path for diagnostics and naming.
 * @param scene Decoded animation and scene records.
 * @param database Current working catalog.
 * @param project Project directory for relative references.
 * @param platform Requested artifact platform.
 * @param error Failure reason.
 * @return True if the source bindings are valid.
 */
NLS_RENDER_API bool AttachAnimationSceneData(const std::filesystem::path& source, ImportedScene& scene, const Core::ImportedAssetDB& database, const std::filesystem::path& project, const std::string& platform, std::string& error);
NLS_RENDER_API std::vector<uint8_t> SerializeAnimationSubAsset(const ImportedScene& scene,const GeneratedSceneSubAsset& subAsset);
}
