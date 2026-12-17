#pragma once

#include "VfxGraph.h"
#include <optional>

namespace NLS::VFX
{
// An expected stage identifies a graph in a runtime settings slot.
bool ValidateGraphShape(const Graph& graph, std::string& error, std::optional<ScriptStage> expectedStage = {});
bool ValidateEmitterSettings(const EmitterAsset& emitter, std::string& error);
bool ValidateEmitterAsset(const EmitterAsset& emitter, std::string& error);
}
