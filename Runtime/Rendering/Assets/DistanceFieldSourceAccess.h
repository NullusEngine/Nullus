#pragma once

#include <utility>

#include "Rendering/Assets/DistanceFieldArtifact.h"

namespace NLS::Render
{
    // The callback may inspect the metadata, but must not retain its pointer.
    template<class Reader>
    decltype(auto) ReadMeshDistanceFieldSource(const std::string& path, Reader&& reader)
    {
        const auto source=FindMeshDistanceFieldSourceSnapshot(path);
        return std::forward<Reader>(reader)(source.get());
    }
}
