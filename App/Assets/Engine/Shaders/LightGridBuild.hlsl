#include "LightGridCommon.hlsli"

StructuredBuffer<uint> u_ForwardLocalLightBuffer : register(t0, space1);
RWStructuredBuffer<uint> u_NumCulledLightsGrid : register(u1, space1);
RWStructuredBuffer<uint> u_CulledLightDataGrid : register(u2, space1);

[numthreads(4, 4, 4)]
void CSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const uint3 gridCoordinate = dispatchThreadId;
    if (any(gridCoordinate >= NLSGetCulledGridSize()))
        return;
    const uint clusterIndex = NLSGetClusterIndex(gridCoordinate.x, gridCoordinate.y, gridCoordinate.z);
    const uint recordBase = clusterIndex * NLS_NUM_CULLED_LIGHTS_GRID_STRIDE;
    const uint capacity = NLSGetMaxLightsPerCluster();
    const uint offset = clusterIndex * capacity;
    uint count = 0u;
    float3 viewTileMin, viewTileMax;
    NLSComputeCellViewAABB(gridCoordinate, viewTileMin, viewTileMax);
    const float3 viewTileCenter = 0.5f * (viewTileMin + viewTileMax);
    const float3 viewTileExtent = viewTileMax - viewTileCenter;
    [loop]
    for (uint lightIndex = 0u; lightIndex < NLSGetSceneLightCount(); ++lightIndex)
    {
        const NLSLightGridLight light = NLSLoadLight(u_ForwardLocalLightBuffer, lightIndex);
        bool intersectsCell = NLSIsGlobalDeferredLight(light);
        if (!intersectsCell)
        {
            const float3 viewSpaceLightPosition = mul(u_LightGridView, float4(light.positionWS, 1.0f)).xyz;
            const float lightRadius = max(light.range, 0.0f);
            const float boxDistanceSq =
                NLSComputeSquaredDistanceFromBoxToPoint(viewTileCenter, viewTileExtent, viewSpaceLightPosition);
            intersectsCell = boxDistanceSq < lightRadius * lightRadius;

            if (intersectsCell && light.type == NLS_LIGHT_TYPE_SPOT)
            {
                const float3 viewSpaceLightDirection =
                    normalize(mul((float3x3)u_LightGridView, light.directionWS));
                const float tanConeAngle = tan(radians(light.outerCutoffDegrees));
                if (tanConeAngle > 0.0f)
                {
                    intersectsCell =
                        !NLSIsAabbOutsideInfiniteAcuteConeApprox(
                            viewSpaceLightPosition,
                            viewSpaceLightDirection,
                            tanConeAngle,
                            viewTileCenter,
                            viewTileExtent);
                }
            }
        }

        if (intersectsCell)
        {
            if (count == capacity)
            {
                u_NumCulledLightsGrid[recordBase] = 0u;
                u_NumCulledLightsGrid[recordBase + 1u] = NLS_LIGHT_GRID_ALL_LIGHTS;
                return;
            }
            u_CulledLightDataGrid[offset + count] = lightIndex;
            ++count;
        }
    }
    // One thread owns the complete cell. Unused slots are never read, so no
    // reset, global atomics, linked lists or compaction dispatch is required.
    u_NumCulledLightsGrid[recordBase] = offset;
    u_NumCulledLightsGrid[recordBase + 1u] = count;
}
