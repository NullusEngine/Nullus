#pragma once

#include "IModelParser.h"

namespace NLS::ModelImport
{
/**
 * @brief Reuse a complete source decode across the import worker and the host.
 * @param request Captured model inputs and writable library directory.
 * @param decode Selected decoder invoked on a miss.
 * @return Independent document or a source error.
 */
Render::ModelReadResult ReadThroughCache(const Render::ModelReadRequest& request,
                                         Render::ModelReadResult (*decode)(const Render::ModelReadRequest&));
} // namespace NLS::ModelImport
