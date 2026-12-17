#pragma once

#include "EngineDef.h"

namespace NLS::Engine
{
// Installs a UIStyle asset resolver backed by the active runtime asset
// manifest and the engine's document resource resolver. Safe to call before
// services exist: it installs a resolver that reports "not ready" until the
// asset service appears.
NLS_ENGINE_API void InstallRuntimeUIStyleAssetResolver();
}
