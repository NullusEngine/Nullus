#pragma once

#include "VfxAuthoring.h"

namespace NLS::VFX
{
bool IsValidVersionReference(const VersionReference& reference);
bool ApplyEmitterSettingsOverrides(EmitterAsset& settings, const Emitter& instance, std::string& error);
}
