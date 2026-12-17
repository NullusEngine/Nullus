#pragma once

#include "VfxGraph.h"
#include <JsonFwd.h>

namespace NLS::VFX
{
nlohmann::json EncodeSystemSettings(const SystemAsset& asset, bool editor);
/// @brief Reads source or compiled settings using the enclosing document's identity mode.
/// @param source Serialized settings object.
/// @param asset Destination updated only after validation.
/// @param error Failure details.
/// @param packaged Require portable file names for renderer references.
/// @return True when all settings are valid.
bool DecodeSystemSettings(const nlohmann::json& source, SystemAsset& asset, std::string& error, bool packaged = false);
}
