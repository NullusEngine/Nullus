// Hand-written declarations for IconBaker-generated tables.
#pragma once

#include <vector>

#include "Core/EditorResourceCatalog.h"
#include "Icons/EditorIconCatalog.h"

namespace NLS::Editor
{
    const std::vector<IconDefinition>& GeneratedIconDefinitions();
    std::vector<EditorResourceRecord> GeneratedIconRecords();
}
