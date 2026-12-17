#ifndef NLS_ENGINE_LIGHT_GRID_COMMON_HLSLI
#define NLS_ENGINE_LIGHT_GRID_COMMON_HLSLI

#include "NullusShaderLibrary/PBRNormals.hlsl"

static const uint NLS_LIGHT_TYPE_POINT = 0u;
static const uint NLS_LIGHT_TYPE_DIRECTIONAL = 1u;
static const uint NLS_LIGHT_TYPE_SPOT = 2u;
static const uint NLS_LIGHT_TYPE_AMBIENT_BOX = 3u;
static const uint NLS_LIGHT_TYPE_AMBIENT_SPHERE = 4u;
static const uint NLS_LIGHT_WORD_STRIDE = 16u;
static const uint NLS_DEFERRED_SCENE_LIGHT_CAPACITY = 32u;
static const uint NLS_NUM_CULLED_LIGHTS_GRID_STRIDE = 2u;
static const float NLS_LIGHTING_SAFE_NORMAL_EPSILON = 1.0e-8f;
static const float NLS_LIGHTING_SAFE_NORMAL_MAX_LENGTH_SQ = 1.0e+20f;
static const float NLS_LIGHTING_SAFE_NORMAL_MAX_COMPONENT = 1.0e+30f;
static const float NLS_PBR_PI = 3.14159265358979323846f;
static const float NLS_PBR_INV_PI = 0.31830988618379067154f;
static const float NLS_PBR_ARTIST_LIGHT_INTENSITY_TO_RADIANCE = NLS_PBR_PI;
static const float NLS_PBR_DIELECTRIC_F0 = 0.04f;
static const float NLS_PBR_MIN_PERCEPTUAL_ROUGHNESS = 0.045f;
static const float NLS_PBR_MAX_NORMAL_VARIANCE = 0.18f;
static const float NLS_PBR_MIN_DISTRIBUTION_DENOMINATOR = 1.0e-12f;
static const float NLS_PBR_MIN_DENOMINATOR = 1.0e-6f;

cbuffer ForwardLightData : register(b0, space1)
{
    float4x4 u_LightGridView;
    float4x4 u_LightGridProjection;
    float4x4 u_LightGridInverseViewProjection;
    float4x4 u_LightGridClipToView;
    float4 u_LightGridCameraWorldPositionNearPlane;
    float4 u_LightGridRenderSizeFarPlane;
    float4 u_LightGridGridParams;
    float4 u_LightGridLightingParams;
    float4 u_LightGridZParams;
    float4 u_LightGridPixelParams;
    uint4 u_DeferredSceneLightWords[128];
};

struct NLSLightGridLight
{
    float3 positionWS;
    float range;
    float3 directionWS;
    uint type;
    float3 color;
    float intensity;
    float outerCutoffDegrees;
};

bool NLSIsFiniteLighting3(float3 value)
{
    return all(value == value) && all(abs(value) < NLS_LIGHTING_SAFE_NORMAL_MAX_COMPONENT);
}

float3 NLSLightingNormalizeFallback(float3 fallback)
{
    const float lengthSq = dot(fallback, fallback);
    if (NLSIsFiniteLighting3(fallback) &&
        lengthSq > NLS_LIGHTING_SAFE_NORMAL_EPSILON &&
        lengthSq < NLS_LIGHTING_SAFE_NORMAL_MAX_LENGTH_SQ)
    {
        return fallback * rsqrt(lengthSq);
    }

    return float3(0.0f, 1.0f, 0.0f);
}

float3 NLSSafeLightingNormalize(float3 value, float3 fallback)
{
    const float lengthSq = dot(value, value);
    if (NLSIsFiniteLighting3(value) &&
        lengthSq > NLS_LIGHTING_SAFE_NORMAL_EPSILON &&
        lengthSq < NLS_LIGHTING_SAFE_NORMAL_MAX_LENGTH_SQ)
    {
        return value * rsqrt(lengthSq);
    }

    return NLSLightingNormalizeFallback(fallback);
}

float3 NLSSafeLightingPerpendicular(float3 normal)
{
    const float3 safeNormal = NLSSafeLightingNormalize(normal, float3(0.0f, 1.0f, 0.0f));
    const float3 reference = abs(safeNormal.y) < 0.999f
        ? float3(0.0f, 1.0f, 0.0f)
        : float3(1.0f, 0.0f, 0.0f);
    return NLSSafeLightingNormalize(cross(reference, safeNormal), float3(0.0f, 0.0f, 1.0f));
}

uint NLSGetGridSizeX() { return (uint)u_LightGridGridParams.x; }
uint NLSGetGridSizeY() { return (uint)u_LightGridGridParams.y; }
uint NLSGetGridSizeZ() { return (uint)u_LightGridGridParams.z; }
uint NLSGetMaxLightsPerCluster() { return (uint)u_LightGridGridParams.w; }
uint NLSGetNumLocalLights() { return (uint)u_LightGridLightingParams.x; }
uint NLSGetSceneLightCount() { return (uint)u_LightGridLightingParams.x; }
float NLSGetDepthFogFactor() { return u_LightGridLightingParams.y; }
float NLSGetAmbientFloor() { return u_LightGridLightingParams.z; }
float NLSGetVisibleAmbientFloor() { return max(NLSGetAmbientFloor(), 0.18f); }
float NLSGetNearPlane() { return u_LightGridCameraWorldPositionNearPlane.w; }
float NLSGetFarPlane() { return u_LightGridRenderSizeFarPlane.w; }
float3 NLSGetCameraWorldPosition() { return u_LightGridCameraWorldPositionNearPlane.xyz; }
float3 NLSGetLightGridZParams() { return u_LightGridZParams.xyz; }
uint3 NLSGetCulledGridSize() { return uint3(NLSGetGridSizeX(), NLSGetGridSizeY(), NLSGetGridSizeZ()); }

float NLSComputeCellNearViewDepthFromZSlice(uint zSlice)
{
    const float3 zParams = NLSGetLightGridZParams();
    float sliceDepth = (exp2((float)zSlice / zParams.z) - zParams.y) / zParams.x;

    if (zSlice == NLSGetGridSizeZ())
        sliceDepth = 2000000.0f;
    if (zSlice == 0u)
        sliceDepth = 0.0f;
    return sliceDepth;
}

static const uint NLS_LIGHT_GRID_ALL_LIGHTS = 0x80000000u;

void NLSComputeCellViewCorner(float2 ndc, float nearDepth, float farDepth,
    out float3 nearCorner, out float3 farCorner)
{
    // Intersect the unprojected ray with view-depth planes. This supports
    // perspective and orthographic projections without assuming linear device Z.
    const float4 a = mul(u_LightGridClipToView, float4(ndc, 0.0f, 1.0f));
    const float4 b = mul(u_LightGridClipToView, float4(ndc, 1.0f, 1.0f));
    const float3 start = a.xyz / a.w;
    const float3 end = b.xyz / b.w;
    const float forwardSign = start.z < 0.0f ? -1.0f : 1.0f;
    const float inverseSpan = 1.0f / (end.z - start.z);
    nearCorner = lerp(start, end, (forwardSign * nearDepth - start.z) * inverseSpan);
    farCorner = lerp(start, end, (forwardSign * farDepth - start.z) * inverseSpan);
}

void NLSComputeCellViewAABB(uint3 gridCoordinate, out float3 viewTileMin, out float3 viewTileMax)
{
    const float2 invRenderSize = float2(u_LightGridRenderSizeFarPlane.z, u_LightGridPixelParams.y);
    const float2 tileSize = float2(2.0f, -2.0f) * max(1.0f, u_LightGridPixelParams.x) * invRenderSize;
    const float2 tileMin = (float2)gridCoordinate.xy * tileSize + float2(-1.0f, 1.0f);
    const float2 tileMax = ((float2)gridCoordinate.xy + 1.0f) * tileSize + float2(-1.0f, 1.0f);
    const float nearDepth = NLSComputeCellNearViewDepthFromZSlice(gridCoordinate.z);
    const float farDepth = NLSComputeCellNearViewDepthFromZSlice(gridCoordinate.z + 1u);
    float3 a0, a1, b0, b1, c0, c1, d0, d1;
    NLSComputeCellViewCorner(float2(tileMin.x, tileMin.y), nearDepth, farDepth, a0, a1);
    NLSComputeCellViewCorner(float2(tileMax.x, tileMin.y), nearDepth, farDepth, b0, b1);
    NLSComputeCellViewCorner(float2(tileMin.x, tileMax.y), nearDepth, farDepth, c0, c1);
    NLSComputeCellViewCorner(float2(tileMax.x, tileMax.y), nearDepth, farDepth, d0, d1);
    viewTileMin = min(min(min(a0, b0), min(c0, d0)), min(min(a1, b1), min(c1, d1))) - 0.001f.xxx;
    viewTileMax = max(max(max(a0, b0), max(c0, d0)), max(max(a1, b1), max(c1, d1))) + 0.001f.xxx;
}

float NLSComputeSquaredDistanceFromBoxToPoint(float3 boxCenter, float3 boxExtent, float3 queryPoint)
{
    const float3 offset = abs(queryPoint - boxCenter) - boxExtent;
    const float3 outside = max(offset, 0.0f.xxx);
    return dot(outside, outside);
}

bool NLSIsAabbOutsideInfiniteAcuteConeApprox(
    float3 coneVertex,
    float3 coneAxis,
    float tanConeAngle,
    float3 aabbCenter,
    float3 aabbExtent)
{
    const float3 d = aabbCenter - coneVertex;
    const float3 safeConeAxis = NLSSafeLightingNormalize(coneAxis, float3(0.0f, 0.0f, -1.0f));
    const float3 m = -NLSSafeLightingNormalize(cross(cross(d, safeConeAxis), safeConeAxis), NLSSafeLightingPerpendicular(safeConeAxis));
    const float3 n = -tanConeAngle * safeConeAxis + m;
    const float dist = dot(d, n);
    const float radius = dot(aabbExtent, abs(n));
    return dist > radius;
}

float NLSClamp01(float value)
{
    return clamp(value, 0.0f, 1.0f);
}

float3 NLSToneMapACES(float3 hdrColor)
{
    if (u_LightGridPixelParams.z > 0.5f) return max(hdrColor, 0.0f.xxx);
    hdrColor = NLSIsFiniteLighting3(hdrColor) ? max(hdrColor, 0.0f.xxx) : 0.0f.xxx;
    const float peakChannel = max(hdrColor.r, max(hdrColor.g, hdrColor.b));
    if (peakChannel > 1.0f)
    {
        const float shoulderExcess = peakChannel - 1.0f;
        const float compressedPeak = 1.0f + shoulderExcess / (1.0f + shoulderExcess);
        hdrColor *= compressedPeak / peakChannel;
    }
    const float a = 2.51f;
    const float b = 0.03f;
    const float c = 2.43f;
    const float d = 0.59f;
    const float e = 0.14f;
    return saturate(
        (hdrColor * (a * hdrColor + b)) /
        max(hdrColor * (c * hdrColor + d) + e, NLS_PBR_MIN_DENOMINATOR.xxx));
}

uint NLSGetClusterIndex(uint x, uint y, uint z)
{
    return x + y * NLSGetGridSizeX() + z * NLSGetGridSizeX() * NLSGetGridSizeY();
}

float NLSViewDepthToSlice(float depth)
{
    const float nearPlane = NLSGetNearPlane();
    const float farPlane = NLSGetFarPlane();
    if (farPlane <= nearPlane || NLSGetGridSizeZ() == 0u)
        return 0.0f;

    const float3 zParams = NLSGetLightGridZParams();
    return max(0.0f, log2(max(1.0f, depth * zParams.x + zParams.y)) * zParams.z);
}

NLSLightGridLight NLSLoadLight(StructuredBuffer<uint> forwardLocalLightBuffer, uint lightIndex)
{
    const uint baseIndex = lightIndex * NLS_LIGHT_WORD_STRIDE;
    NLSLightGridLight light;
    light.positionWS = float3(asfloat(forwardLocalLightBuffer[baseIndex + 0u]), asfloat(forwardLocalLightBuffer[baseIndex + 1u]), asfloat(forwardLocalLightBuffer[baseIndex + 2u]));
    light.range = asfloat(forwardLocalLightBuffer[baseIndex + 3u]);
    light.directionWS = NLSSafeLightingNormalize(
        float3(asfloat(forwardLocalLightBuffer[baseIndex + 4u]), asfloat(forwardLocalLightBuffer[baseIndex + 5u]), asfloat(forwardLocalLightBuffer[baseIndex + 6u])),
        float3(0.0f, -1.0f, 0.0f));
    light.type = forwardLocalLightBuffer[baseIndex + 7u];
    light.color = float3(asfloat(forwardLocalLightBuffer[baseIndex + 8u]), asfloat(forwardLocalLightBuffer[baseIndex + 9u]), asfloat(forwardLocalLightBuffer[baseIndex + 10u]));
    light.intensity = asfloat(forwardLocalLightBuffer[baseIndex + 11u]);
    light.outerCutoffDegrees = asfloat(forwardLocalLightBuffer[baseIndex + 12u]);
    return light;
}

uint NLSLoadDeferredSceneLightWord(uint wordIndex)
{
    const uint4 packedWords = u_DeferredSceneLightWords[wordIndex >> 2u];
    return packedWords[wordIndex & 3u];
}

NLSLightGridLight NLSLoadDeferredSceneLight(uint lightIndex)
{
    const uint baseIndex = lightIndex * NLS_LIGHT_WORD_STRIDE;
    NLSLightGridLight light;
    light.positionWS = float3(
        asfloat(NLSLoadDeferredSceneLightWord(baseIndex + 0u)),
        asfloat(NLSLoadDeferredSceneLightWord(baseIndex + 1u)),
        asfloat(NLSLoadDeferredSceneLightWord(baseIndex + 2u)));
    light.range = asfloat(NLSLoadDeferredSceneLightWord(baseIndex + 3u));
    light.directionWS = NLSSafeLightingNormalize(
        float3(
            asfloat(NLSLoadDeferredSceneLightWord(baseIndex + 4u)),
            asfloat(NLSLoadDeferredSceneLightWord(baseIndex + 5u)),
            asfloat(NLSLoadDeferredSceneLightWord(baseIndex + 6u))),
        float3(0.0f, -1.0f, 0.0f));
    light.type = NLSLoadDeferredSceneLightWord(baseIndex + 7u);
    light.color = float3(
        asfloat(NLSLoadDeferredSceneLightWord(baseIndex + 8u)),
        asfloat(NLSLoadDeferredSceneLightWord(baseIndex + 9u)),
        asfloat(NLSLoadDeferredSceneLightWord(baseIndex + 10u)));
    light.intensity = asfloat(NLSLoadDeferredSceneLightWord(baseIndex + 11u));
    light.outerCutoffDegrees = asfloat(NLSLoadDeferredSceneLightWord(baseIndex + 12u));
    return light;
}

bool NLSIsAmbientLight(NLSLightGridLight light)
{
    return light.type == NLS_LIGHT_TYPE_AMBIENT_BOX || light.type == NLS_LIGHT_TYPE_AMBIENT_SPHERE;
}

bool NLSIsGlobalDeferredLight(NLSLightGridLight light)
{
    return light.type == NLS_LIGHT_TYPE_DIRECTIONAL || NLSIsAmbientLight(light);
}

uint NLSComputeClusterIndexFromWorldPosition(float3 worldPosition)
{
    if (all(NLSGetCulledGridSize() == uint3(1u, 1u, 1u)))
        return 0u;
    const float4 viewPosition4 = mul(u_LightGridView, float4(worldPosition, 1.0f));
    const float depth = -viewPosition4.z;
    const float4 clip = mul(u_LightGridProjection, float4(viewPosition4.xyz, 1.0f));
    const float2 ndc = clip.xy / max(abs(clip.w), 1e-5f);
    const float2 pixel = saturate(float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f)) * u_LightGridRenderSizeFarPlane.xy;
    const float pixelSize = max(1.0f, u_LightGridPixelParams.x);
    const uint x = min(NLSGetGridSizeX() - 1u, (uint)(pixel.x / pixelSize));
    const uint y = min(NLSGetGridSizeY() - 1u, (uint)(pixel.y / pixelSize));
    const uint z = min(NLSGetGridSizeZ() - 1u, (uint)NLSViewDepthToSlice(depth));
    return NLSGetClusterIndex(x, y, z);
}

uint2 NLSLoadClusterLightRange(StructuredBuffer<uint> grid,
    StructuredBuffer<uint> indices, float3 worldPosition, uint lightCount)
{
    // An explicit full-list mode never dereferences the placeholder grid.
    [branch]
    if (u_LightGridPixelParams.w < -0.5f)
        return uint2(0u, NLS_LIGHT_GRID_ALL_LIGHTS);
    const uint cells = NLSGetGridSizeX() * NLSGetGridSizeY() * NLSGetGridSizeZ();
    const uint cluster = NLSComputeClusterIndexFromWorldPosition(worldPosition);
    if (cells == 0u || cluster >= cells)
        return uint2(0u, NLS_LIGHT_GRID_ALL_LIGHTS);
    const uint base = cluster * NLS_NUM_CULLED_LIGHTS_GRID_STRIDE;
    const uint2 range = uint2(grid[base], grid[base + 1u]);
    if ((range.y & NLS_LIGHT_GRID_ALL_LIGHTS) != 0u)
        return range;
    const uint words = cells * NLSGetMaxLightsPerCluster();
    if (range.y > lightCount || range.x > words || range.y > words - range.x)
        return uint2(0u, NLS_LIGHT_GRID_ALL_LIGHTS);
    return range;
}

uint NLSGetClusterLightCount(uint2 range, uint lightCount)
{
    return (range.y & NLS_LIGHT_GRID_ALL_LIGHTS) != 0u ? lightCount : min(range.y, lightCount);
}

uint NLSGetClusterLightIndex(StructuredBuffer<uint> indices, uint2 range, uint index)
{
    [branch]
    if ((range.y & NLS_LIGHT_GRID_ALL_LIGHTS) != 0u)
        return index;
    return indices[range.x + index];
}

float NLSComputePointAttenuation(NLSLightGridLight light, float distanceToLight)
{
    if (!isfinite(light.range) || !isfinite(distanceToLight) || light.range <= 0.0f || distanceToLight >= light.range)
        return 0.0f;

    const float rawDistanceSquared = distanceToLight * distanceToLight;
    const float distanceSquared = max(distanceToLight * distanceToLight, 1.0e-4f);
    const float rangeSquared = light.range * light.range;
    const float rangeRatio = rawDistanceSquared / rangeSquared;
    float smoothFactor = saturate(1.0f - rangeRatio * rangeRatio);
    smoothFactor *= smoothFactor;
    return smoothFactor / distanceSquared;
}

float3 NLSSafePbrAlbedo(float3 albedo)
{
    return NLSIsFiniteLighting3(albedo) ? saturate(albedo) : 0.0f.xxx;
}

float NLSSafePbrMetallic(float metallic)
{
    return isfinite(metallic) ? saturate(metallic) : 0.0f;
}

float NLSSafePbrRoughness(float roughness)
{
    return isfinite(roughness)
        ? clamp(roughness, NLS_PBR_MIN_PERCEPTUAL_ROUGHNESS, 1.0f)
        : 1.0f;
}

float NLSFilterPerceptualRoughness(float3 safeNormalWS, float roughness)
{
    const float3 normalDx = ddx(safeNormalWS);
    const float3 normalDy = ddy(safeNormalWS);
    float normalVariance = max(dot(normalDx, normalDx), dot(normalDy, normalDy));
    normalVariance = isfinite(normalVariance)
        ? clamp(normalVariance, 0.0f, NLS_PBR_MAX_NORMAL_VARIANCE)
        : 0.0f;

    const float safeRoughness = NLSSafePbrRoughness(roughness);
    const float roughnessSquared = safeRoughness * safeRoughness;
    return NLSSafePbrRoughness(sqrt(saturate(roughnessSquared + normalVariance)));
}

float NLSSafePbrAo(float ao)
{
    return isfinite(ao) ? saturate(ao) : 1.0f;
}

float NLSDistributionGGX(float ndoth, float perceptualRoughness)
{
    const float alpha = perceptualRoughness * perceptualRoughness;
    const float alphaSquared = alpha * alpha;
    const float denominatorTerm = ndoth * ndoth * (alphaSquared - 1.0f) + 1.0f;
    return alphaSquared /
        max(NLS_PBR_PI * denominatorTerm * denominatorTerm, NLS_PBR_MIN_DISTRIBUTION_DENOMINATOR);
}

float NLSGeometrySchlickGGX(float ndotDirection, float perceptualRoughness)
{
    const float remappedRoughness = perceptualRoughness + 1.0f;
    const float k = remappedRoughness * remappedRoughness * 0.125f;
    return ndotDirection /
        max(ndotDirection * (1.0f - k) + k, NLS_PBR_MIN_DENOMINATOR);
}

float NLSGeometrySmith(float ndotv, float ndotl, float perceptualRoughness)
{
    return NLSGeometrySchlickGGX(ndotv, perceptualRoughness) *
        NLSGeometrySchlickGGX(ndotl, perceptualRoughness);
}

float3 NLSFresnelSchlick(float viewDotHalf, float3 f0)
{
    const float oneMinusViewDotHalf = 1.0f - saturate(viewDotHalf);
    const float fresnelFactor = oneMinusViewDotHalf * oneMinusViewDotHalf *
        oneMinusViewDotHalf * oneMinusViewDotHalf * oneMinusViewDotHalf;
    return f0 + (1.0f.xxx - f0) * fresnelFactor;
}

float3 NLSEvaluateCookTorranceShadingDirect(
    float3 shadingNormalWS,
    float3 viewDir,
    float3 lightDir,
    float3 safeAlbedo,
    float safeMetallic,
    float safeRoughness,
    float3 lightColor,
    float lightIntensity,
    float attenuation)
{
    const float ndotv = saturate(dot(shadingNormalWS, viewDir));
    const float ndotl = saturate(dot(shadingNormalWS, lightDir));
    if (ndotl <= 0.0f)
        return 0.0f.xxx;

    const float3 dielectricF0 = NLS_PBR_DIELECTRIC_F0.xxx;
    const float3 f0 = lerp(dielectricF0, safeAlbedo, safeMetallic);
    float3 fresnel = f0;
    float3 specular = 0.0f.xxx;
    if (ndotv > 0.0f)
    {
        const float3 halfVector = NLSSafeLightingNormalize(lightDir + viewDir, shadingNormalWS);
        const float ndoth = saturate(dot(shadingNormalWS, halfVector));
        const float viewDotHalf = saturate(dot(viewDir, halfVector));
        fresnel = NLSFresnelSchlick(viewDotHalf, f0);
        const float distribution = NLSDistributionGGX(ndoth, safeRoughness);
        const float geometry = NLSGeometrySmith(ndotv, ndotl, safeRoughness);
        const float3 numerator = distribution * geometry * fresnel;
        const float denominator = max(
            4.0f * ndotv * ndotl,
            NLS_PBR_MIN_DENOMINATOR);
        specular = numerator / denominator;
    }
    const float3 kd = (1.0f.xxx - fresnel) * (1.0f - safeMetallic);
    const float3 diffuse = kd * safeAlbedo * NLS_PBR_INV_PI;
    const float3 brdf = diffuse + specular;

    const float3 safeLightColor = NLSIsFiniteLighting3(lightColor) ? max(lightColor, 0.0f.xxx) : 0.0f.xxx;
    const float safeIntensity = isfinite(lightIntensity) ? max(lightIntensity, 0.0f) : 0.0f;
    const float visibility = isfinite(attenuation) ? max(attenuation, 0.0f) : 0.0f;
    const float3 radiance = safeLightColor *
        (safeIntensity * NLS_PBR_ARTIST_LIGHT_INTENSITY_TO_RADIANCE);
    return brdf * radiance * ndotl * visibility;
}

float3 NLSEvaluateCookTorranceDirect(
    float3 geometryNormalWS,
    float3 shadingNormalWS,
    float3 viewDir,
    float3 lightDir,
    float3 safeAlbedo,
    float safeMetallic,
    float safeRoughness,
    float3 lightColor,
    float lightIntensity,
    float attenuation)
{
    const float geometryNdotL = dot(geometryNormalWS, lightDir);
    const float geometryNdotV = dot(geometryNormalWS, viewDir);
    if (geometryNdotL <= 0.0f || geometryNdotV <= 0.0f)
        return 0.0f.xxx;
    const float shadingNdotL = dot(shadingNormalWS, lightDir);
    const float shadingNdotV = dot(shadingNormalWS, viewDir);
    const float geometryFade = NLSGeometryHorizonVisibility(geometryNdotL, shadingNdotL) *
        NLSGeometryHorizonVisibility(geometryNdotV, shadingNdotV);

    const float3 shadingDirect = NLSEvaluateCookTorranceShadingDirect(
        shadingNormalWS,
        viewDir,
        lightDir,
        safeAlbedo,
        safeMetallic,
        safeRoughness,
        lightColor,
        lightIntensity,
        attenuation);
    return shadingDirect * geometryFade;
}

float3 NLSAccumulateClusteredLightingPhong(
    StructuredBuffer<uint> forwardLocalLightBuffer,
    StructuredBuffer<uint> numCulledLightsGrid,
    StructuredBuffer<uint> culledLightDataGrid,
    float3 worldPosition,
    float3 normalWS,
    float3 baseColor,
    float3 specularColor,
    float shininess)
{
    const uint availableLights = NLSGetSceneLightCount();
    const uint2 lightRange = NLSLoadClusterLightRange(numCulledLightsGrid, culledLightDataGrid, worldPosition, availableLights);
    const uint count = NLSGetClusterLightCount(lightRange, availableLights);
    const float3 safeNormalWS = NLSSafeLightingNormalize(normalWS, float3(0.0f, 0.0f, 1.0f));
    const float3 viewDir = NLSSafeLightingNormalize(NLSGetCameraWorldPosition() - worldPosition, safeNormalWS);
    float3 lighting = baseColor * NLSGetAmbientFloor();

    [loop]
    for (uint i = 0u; i < count; ++i)
    {
        const NLSLightGridLight light = NLSLoadLight(forwardLocalLightBuffer, NLSGetClusterLightIndex(culledLightDataGrid, lightRange, i));
        if (light.type == NLS_LIGHT_TYPE_AMBIENT_BOX || light.type == NLS_LIGHT_TYPE_AMBIENT_SPHERE)
        {
            lighting += baseColor * light.color * max(light.intensity, 0.0f);
            continue;
        }

        float3 lightDir = 0.0f.xxx;
        float attenuation = 1.0f;
        if (light.type == NLS_LIGHT_TYPE_DIRECTIONAL)
        {
            lightDir = NLSSafeLightingNormalize(-light.directionWS, float3(0.0f, 1.0f, 0.0f));
        }
        else
        {
            const float3 toLight = light.positionWS - worldPosition;
            const float distanceToLight = length(toLight);
            if (distanceToLight > max(light.range, 0.0001f))
                continue;

            lightDir = NLSSafeLightingNormalize(toLight, safeNormalWS);
            attenuation = NLSComputePointAttenuation(light, distanceToLight);
            if (light.type == NLS_LIGHT_TYPE_SPOT)
            {
                const float spotCos = dot(NLSSafeLightingNormalize(-light.directionWS, lightDir), lightDir);
                const float outerCutoffCos = cos(radians(light.outerCutoffDegrees));
                attenuation *= saturate((spotCos - outerCutoffCos) / max(1.0f - outerCutoffCos, 1e-3f));
            }
        }

        const float ndotl = saturate(dot(safeNormalWS, lightDir));
        const float3 halfVector = NLSSafeLightingNormalize(lightDir + viewDir, safeNormalWS);
        const float specularTerm = pow(saturate(dot(safeNormalWS, halfVector)), max(shininess, 1.0f));
        lighting += baseColor * light.color * (ndotl * light.intensity * attenuation);
        lighting += specularColor * light.color * (specularTerm * light.intensity * attenuation);
    }

    return lighting;
}

float3 NLSAccumulateClusteredLightingPBR(
    StructuredBuffer<uint> forwardLocalLightBuffer,
    StructuredBuffer<uint> numCulledLightsGrid,
    StructuredBuffer<uint> culledLightDataGrid,
    float3 worldPosition,
    float3 geometryNormalWS,
    float3 shadingNormalWS,
    float3 albedo,
    float metallic,
    float roughness,
    float ao)
{
    const uint availableLights = NLSGetSceneLightCount();
    const uint2 lightRange = NLSLoadClusterLightRange(numCulledLightsGrid, culledLightDataGrid, worldPosition, availableLights);
    const uint count = NLSGetClusterLightCount(lightRange, availableLights);
    const float3 safeGeometryNormalWS = NLSSafeLightingNormalize(
        geometryNormalWS,
        float3(0.0f, 0.0f, 1.0f));
    const float3 safeShadingNormalWS = NLSSafeLightingNormalize(
        shadingNormalWS,
        safeGeometryNormalWS);
    const float3 viewDir = NLSSafeLightingNormalize(
        NLSGetCameraWorldPosition() - worldPosition,
        safeGeometryNormalWS);
    const float3 safeAlbedo = NLSSafePbrAlbedo(albedo);
    const float safeMetallic = NLSSafePbrMetallic(metallic);
    const float filteredRoughness = NLSFilterPerceptualRoughness(safeShadingNormalWS, roughness);
    const float safeAo = NLSSafePbrAo(ao);
    float3 lighting = safeAlbedo * (NLSGetVisibleAmbientFloor() * safeAo);

    [loop]
    for (uint i = 0u; i < count; ++i)
    {
        const NLSLightGridLight light = NLSLoadLight(forwardLocalLightBuffer, NLSGetClusterLightIndex(culledLightDataGrid, lightRange, i));
        // Keep light directions and BRDF evaluation branch-local for AMD Vulkan loop code generation.
        float3 contribution = 0.0f.xxx;
        if (light.type == NLS_LIGHT_TYPE_DIRECTIONAL)
        {
            const float3 lightDir = NLSSafeLightingNormalize(-light.directionWS, float3(0.0f, 1.0f, 0.0f));
            contribution = NLSEvaluateCookTorranceDirect(
                safeGeometryNormalWS,
                safeShadingNormalWS,
                viewDir,
                lightDir,
                safeAlbedo,
                safeMetallic,
                filteredRoughness,
                light.color,
                light.intensity,
                1.0f);
        }
        else if (NLSIsAmbientLight(light))
        {
            contribution = safeAlbedo * light.color * max(light.intensity, 0.0f) * safeAo;
        }
        else
        {
            const float3 toLight = light.positionWS - worldPosition;
            const float distanceToLight = length(toLight);
            const float3 lightDir = NLSSafeLightingNormalize(toLight, safeGeometryNormalWS);
            float attenuation = NLSComputePointAttenuation(light, distanceToLight);
            if (light.type == NLS_LIGHT_TYPE_SPOT)
            {
                const float spotCos = dot(NLSSafeLightingNormalize(-light.directionWS, lightDir), lightDir);
                const float outerCutoffCos = cos(radians(light.outerCutoffDegrees));
                attenuation *= saturate((spotCos - outerCutoffCos) / max(1.0f - outerCutoffCos, 1e-3f));
            }
            attenuation *= distanceToLight <= max(light.range, 0.0001f) ? 1.0f : 0.0f;
            contribution = NLSEvaluateCookTorranceDirect(
                safeGeometryNormalWS,
                safeShadingNormalWS,
                viewDir,
                lightDir,
                safeAlbedo,
                safeMetallic,
                filteredRoughness,
                light.color,
                light.intensity,
                attenuation);
        }

        lighting += contribution;
    }

    return lighting;
}

float3 NLSCombineAmbientAndDirectLighting(
    float3 ambientLighting,
    float3 directLighting,
    float directVisibility)
{
    return ambientLighting + directLighting * directVisibility;
}

float3 NLSAccumulateSceneAmbientLightingPBR(
    StructuredBuffer<uint> forwardLocalLightBuffer,
    float3 albedo,
    float ao)
{
    const float3 safeAlbedo = NLSSafePbrAlbedo(albedo);
    const float safeAo = NLSSafePbrAo(ao);
    float3 lighting = safeAlbedo * (NLSGetVisibleAmbientFloor() * safeAo);

    [loop]
    for (uint lightIndex = 0u; lightIndex < NLSGetSceneLightCount(); ++lightIndex)
    {
        const NLSLightGridLight light = NLSLoadLight(forwardLocalLightBuffer, lightIndex);
        if (NLSIsAmbientLight(light))
            lighting += safeAlbedo * light.color * max(light.intensity, 0.0f) * safeAo;
    }

    return lighting;
}

float3 NLSAccumulateDeferredLightingPBR(
    StructuredBuffer<uint> forwardLocalLightBuffer,
    StructuredBuffer<uint> numCulledLightsGrid,
    StructuredBuffer<uint> culledLightDataGrid,
    float3 worldPosition,
    float3 geometryNormalWS,
    float3 shadingNormalWS,
    float3 albedo,
    float metallic,
    float roughness,
    float ao,
    float directVisibility)
{
    // DeferredLighting decodes and constrains both normals before entering the shared light loop.
    const float3 safeGeometryNormalWS = geometryNormalWS;
    const float3 safeShadingNormalWS = shadingNormalWS;
    const float3 viewDir = NLSSafeLightingNormalize(
        NLSGetCameraWorldPosition() - worldPosition,
        safeGeometryNormalWS);
    const float3 safeAlbedo = NLSSafePbrAlbedo(albedo);
    const float safeMetallic = NLSSafePbrMetallic(metallic);
    const float filteredRoughness = NLSFilterPerceptualRoughness(safeShadingNormalWS, roughness);
    const float safeAo = NLSSafePbrAo(ao);
    const float safeDirectVisibility = isfinite(directVisibility) ? saturate(directVisibility) : 1.0f;
    const uint availableLights = NLSGetSceneLightCount();
    const uint2 lightRange = NLSLoadClusterLightRange(numCulledLightsGrid, culledLightDataGrid, worldPosition, availableLights);
    const uint count = NLSGetClusterLightCount(lightRange, availableLights);
    float3 lighting = safeAlbedo * (NLSGetVisibleAmbientFloor() * safeAo);
    float3 directLighting = 0.0f.xxx;

    [loop]
    for (uint i = 0u; i < count; ++i)
    {
        const uint lightIndex = NLSGetClusterLightIndex(culledLightDataGrid, lightRange, i);
        const NLSLightGridLight light = NLSLoadLight(forwardLocalLightBuffer, lightIndex);
        if (NLSIsAmbientLight(light))
        {
            lighting += safeAlbedo * light.color * max(light.intensity, 0.0f) * safeAo;
            continue;
        }

        float3 lightDir = 0.0f.xxx;
        float attenuation = 1.0f;
        if (light.type == NLS_LIGHT_TYPE_DIRECTIONAL)
        {
            lightDir = NLSSafeLightingNormalize(-light.directionWS, float3(0.0f, 1.0f, 0.0f));
        }
        else
        {
            const float3 toLight = light.positionWS - worldPosition;
            const float distanceToLight = length(toLight);
            if (distanceToLight > max(light.range, 0.0001f))
                continue;

            lightDir = NLSSafeLightingNormalize(toLight, safeGeometryNormalWS);
            attenuation = NLSComputePointAttenuation(light, distanceToLight);
            if (light.type == NLS_LIGHT_TYPE_SPOT)
            {
                const float spotCos = dot(NLSSafeLightingNormalize(-light.directionWS, lightDir), lightDir);
                const float outerCutoffCos = cos(radians(light.outerCutoffDegrees));
                attenuation *= saturate((spotCos - outerCutoffCos) / max(1.0f - outerCutoffCos, 1e-3f));
            }
        }

        directLighting += NLSEvaluateCookTorranceDirect(
            safeGeometryNormalWS,
            safeShadingNormalWS,
            viewDir,
            lightDir,
            safeAlbedo,
            safeMetallic,
            filteredRoughness,
            light.color,
            light.intensity,
            attenuation);
    }

    return NLSCombineAmbientAndDirectLighting(
        lighting,
        directLighting,
        safeDirectVisibility);
}

#endif
