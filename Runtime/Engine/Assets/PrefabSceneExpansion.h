#pragma once

#include "EngineDef.h"
#include "Serialize/ObjectGraphDocument.h"
#include <functional>

namespace NLS::Engine
{
using PrefabGraphResolver = std::function<std::optional<ObjectGraphDocument>(
    const ObjectIdentifier&, std::string&)>;

// Produces a self-contained scene graph for the Player without instantiating
// components or loading authoring files. Failure leaves the input unchanged.
NLS_ENGINE_API bool ExpandPrefabInstances(
    ObjectGraphDocument& document, const PrefabGraphResolver& resolver, std::string& error);
}
