#pragma once

#include <cstdint>

namespace NLS::Engine
{
enum class CullReason : uint8_t
{
    Visible,
    Inactive,
    LayerMasked,
    DistanceCulled,
    SpatialMiss,
    FrustumCulled,
    LODInactive,
    HLODChildSuppressed,
    HLODProxyInactive,
    Occluded,
    NotResident,
    MissingMesh,
    InvalidMaterial,
    BackendUnsupported
};
}
