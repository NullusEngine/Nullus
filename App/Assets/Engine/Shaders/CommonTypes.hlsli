#ifndef NLS_ENGINE_COMMON_TYPES_HLSLI
#define NLS_ENGINE_COMMON_TYPES_HLSLI

#include "NullusShaderLibrary/Common.hlsl"
#include "NullusShaderLibrary/Skinning.hlsl"

#if !defined(NLS_COMMON_TYPES_SHADER_LIBRARY_INTEROP)
struct VSInput
{

    float3 Position : POSITION;
    float2 TexCoord : TEXCOORD0;
    float3 Normal : NORMAL;
    float3 Tangent : TEXCOORD1;
    float3 Bitangent : TEXCOORD2;
    NLS_SKIN_ATTRIBUTES
};

struct VSOutput
{
    float4 PositionCS : SV_Position;
    float3 PositionWS : TEXCOORD0;
    float3 NormalWS : TEXCOORD1;
    float3 TangentWS : TEXCOORD2;
    float3 BitangentWS : TEXCOORD3;
    float2 TexCoord : TEXCOORD4;
};
#endif

struct NLSTangentFrame
{
    float3 tangentWS;
    float3 bitangentWS;
    float3 normalWS;
};

#if !defined(NLS_COMMON_TYPES_SHADER_LIBRARY_INTEROP)
#if !defined(NLS_OBJECT_DRAW_CONSTANTS_INCLUDED)
#define NLS_OBJECT_DRAW_CONSTANTS_INCLUDED
#if defined(NLS_SPIRV)
struct NLSObjectDrawConstants
{
    uint objectIndex;
    uint objectFlags;
    uint objectPadding0;
    uint objectPadding1;
};
[[vk::push_constant]] ConstantBuffer<NLSObjectDrawConstants> g_NLSObjectDrawConstants;
#define u_ObjectIndex g_NLSObjectDrawConstants.objectIndex
#define u_ObjectFlags g_NLSObjectDrawConstants.objectFlags
#define u_ObjectPadding0 g_NLSObjectDrawConstants.objectPadding0
#define u_ObjectPadding1 g_NLSObjectDrawConstants.objectPadding1
#else
cbuffer ObjectIndexConstants : register(b1, space3)
{
    uint u_ObjectIndex;
    uint u_ObjectFlags;
    uint u_ObjectPadding0;
    uint u_ObjectPadding1;
};
#endif
static const uint NLS_OBJECT_FLAG_RECEIVE_SHADOWS = 1u;
static const uint NLS_OBJECT_FLAG_CAST_SHADOWS = 2u;

// Dithered LOD cross-fade. u_ObjectPadding0 packs coverage in bits 0..7 and an
// inversion bit at bit 8. NLS_LOD_FADE_OPAQUE disables dithering entirely so all
// ordinary draws pass through untouched.
static const uint NLS_LOD_FADE_OPAQUE = 0xFFFFFFFFu;

// Must stay `static`: a plain file-scope `const` in HLSL is an *external* global,
// so DXC packs it into a synthetic `$Globals` cbuffer at b1/space0. Nothing binds
// that register, and every shader that includes this header then fails D3D12
// pipeline creation with "Shader CBV descriptor range ... is not fully bound in
// root signature". These are compile-time constants, so give them internal
// linkage like the NLS_OBJECT_FLAG_* pair above.
static const uint NLS_LOD_FADE_COVERAGE_MASK = 0xFFu;
static const uint NLS_LOD_FADE_INVERTED = 1u << 8u;

float NLSLodDitherThreshold(const uint2 pixel, const uint frameIndex)
{
    // 4x4 ordered Bayer matrix, offset per frame so the pattern does not freeze.
    const uint2 p = (pixel + uint2(frameIndex, frameIndex * 7u)) & 3u;
    const uint index = p.y * 4u + p.x;
    static const float kBayer4x4[16] = {
         0.0f,  8.0f,  2.0f, 10.0f,
        12.0f,  4.0f, 14.0f,  6.0f,
         3.0f, 11.0f,  1.0f,  9.0f,
        15.0f,  7.0f, 13.0f,  5.0f};
    return (kBayer4x4[index] + 0.5f) / 16.0f;
}

// Returns true when this pixel must be discarded. Coverage 0..255 selects how much
// of the surface is kept; the inverted variant keeps the exact complement, so the
// outgoing and incoming LOD levels never both cover or both skip the same pixel.
bool NLSLodCrossFadeClip(const uint fadeParams, const float2 positionCS, const uint frameIndex)
{
    if (fadeParams == NLS_LOD_FADE_OPAQUE || fadeParams == 0u)
        return false;
    const uint coverage = fadeParams & NLS_LOD_FADE_COVERAGE_MASK;
    // In the pixel stage SV_Position is already in pixel coordinates.
    const uint2 pixel = uint2(positionCS);
    const float threshold = NLSLodDitherThreshold(pixel, frameIndex) * 256.0f;
    const bool keep = threshold < (float)coverage;
    return (fadeParams & NLS_LOD_FADE_INVERTED) != 0u ? keep : !keep;
}
#endif
#endif

static const float NLS_SAFE_NORMAL_EPSILON = 1.0e-8f;
static const float NLS_SAFE_NORMAL_MAX_LENGTH_SQ = 1.0e+20f;

float3 NLSTransformNormalDirection(float3x3 model, float3 normal)
{
    const float3 fallback = mul(model, normal);
    const float3 row0 = float3(model._11, model._12, model._13);
    const float3 row1 = float3(model._21, model._22, model._23);
    const float3 row2 = float3(model._31, model._32, model._33);
    const float det = dot(row0, cross(row1, row2));
    const float3x3 cofactors = float3x3(
        cross(row1, row2),
        cross(row2, row0),
        cross(row0, row1));
    const float orientation = det < 0.0f ? -1.0f : 1.0f;
    const float3 transformed = abs(det) > NLS_SAFE_NORMAL_EPSILON
        ? mul(cofactors, normal) * orientation
        : fallback;
    return NLSSafeNormalize(transformed, fallback);
}

float3 NLSSafePerpendicular(float3 normalWS)
{
    const float3 safeNormalWS = NLSSafeNormalize(normalWS, float3(0.0f, 0.0f, 1.0f));
    const float3 reference = abs(safeNormalWS.z) < 0.999f
        ? float3(0.0f, 0.0f, 1.0f)
        : float3(0.0f, 1.0f, 0.0f);
    return NLSSafeNormalize(cross(reference, safeNormalWS), float3(1.0f, 0.0f, 0.0f));
}

NLSTangentFrame NLSBuildSafeTangentFrame(float3 normalWS, float3 tangentWS, float3 bitangentWS)
{
    NLSTangentFrame frame;
    frame.normalWS = NLSSafeNormalize(normalWS, float3(0.0f, 0.0f, 1.0f));

    const float3 tangentCandidate = tangentWS - frame.normalWS * dot(tangentWS, frame.normalWS);
    const float tangentLengthSq = dot(tangentCandidate, tangentCandidate);
    if (NLSIsFinite3(tangentCandidate) && tangentLengthSq > NLS_SAFE_NORMAL_EPSILON && tangentLengthSq < NLS_SAFE_NORMAL_MAX_LENGTH_SQ)
        frame.tangentWS = tangentCandidate * rsqrt(tangentLengthSq);
    else
        frame.tangentWS = NLSSafePerpendicular(frame.normalWS);

    const float3 bitangentCandidate =
        bitangentWS -
        frame.normalWS * dot(bitangentWS, frame.normalWS) -
        frame.tangentWS * dot(bitangentWS, frame.tangentWS);
    const float bitangentLengthSq = dot(bitangentCandidate, bitangentCandidate);
    if (NLSIsFinite3(bitangentCandidate) && bitangentLengthSq > NLS_SAFE_NORMAL_EPSILON && bitangentLengthSq < NLS_SAFE_NORMAL_MAX_LENGTH_SQ)
        frame.bitangentWS = bitangentCandidate * rsqrt(bitangentLengthSq);
    else
        frame.bitangentWS = NLSNormalizeFallback(cross(frame.normalWS, frame.tangentWS));

    return frame;
}

NLSTangentFrame NLSOrientTangentFrameForFace(NLSTangentFrame frame, bool isFrontFace)
{
    const float faceSign = isFrontFace ? 1.0f : -1.0f;
    frame.normalWS *= faceSign;
    frame.bitangentWS *= faceSign;
    return frame;
}

float3x3 NLSBuildTangentToWorldMatrix(NLSTangentFrame frame)
{
    return float3x3(frame.tangentWS, frame.bitangentWS, frame.normalWS);
}

float3 NLSApplyTangentNormal(float3 tangentNormal, NLSTangentFrame frame)
{
    return NLSSafeNormalize(mul(tangentNormal, NLSBuildTangentToWorldMatrix(frame)), frame.normalWS);
}

#endif
