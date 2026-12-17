#include "../../Engine/Shaders/CommonTypes.hlsli"

cbuffer FrameConstants : register(b0, space0)
{
    float4x4 u_ViewProjection;
    float3 u_CameraWorldPos;
    float u_Time;
    float4x4 u_ViewProjectionNoTranslation;
};

cbuffer ObjectConstants : register(b0, space3)
{
    float4x4 u_Model;
};

cbuffer MaterialConstants : register(b0, space2)
{
    float4 u_PreviewKey;
    float4 u_PreviewFill;
    float4 u_KeyColor;
    float4 u_FillColor;
    float4 u_PreviewAlbedo;
    float u_PreviewAmbient;
    float u_WireOpacity;
};

struct PreviewVertex
{
    float4 position : SV_Position;
    float3 normal : TEXCOORD0;
    float3 view : TEXCOORD1;
};

PreviewVertex VSMain(VSInput input)
{
    PreviewVertex output;
    float4 world = mul(u_Model, float4(input.Position, 1));
    output.position = mul(u_ViewProjection, world);
    // The preview looks along +Z while the renderer builds a right-handed view.
    output.position.x = -output.position.x;
    if (u_WireOpacity > 0)
        output.position.z -= output.position.w / 16777216.0f;
    output.normal = mul((float3x3)u_Model, input.Normal);
    output.view = u_CameraWorldPos - world.xyz;
    return output;
}

float GrazingWeight(float cosine)
{
    float edge = 1.0f - saturate(cosine);
    float square = edge * edge;
    return square * square * edge;
}

float3 DirectLight(float4 light, float3 normal, float3 view, float3 diffuse)
{
    const float roughness = 0.25f;
    float3 halfVector = normalize(view + light.xyz);
    float nl = saturate(dot(normal, light.xyz));
    float nv = abs(dot(normal, view));
    float nh = saturate(dot(normal, halfVector));
    float lh = saturate(dot(light.xyz, halfVector));
    float grazing = lh * lh - 0.5f;
    float scatter = (1 + grazing * GrazingWeight(nl)) * (1 + grazing * GrazingWeight(nv));
    float sum = nl * lerp(nv, 1, roughness) + nv * lerp(nl, 1, roughness);
    float denom = 1 + nh * nh * (roughness * roughness - 1);
    float gloss = (0.5f * roughness * roughness) / ((sum + 1e-5f) * (denom * denom + 1e-7f));
    float fresnel = lerp(0.2209163f, 1, GrazingWeight(lh));
    return light.w * nl * (diffuse * scatter + sqrt(max(gloss, 1e-4f)) * fresnel);
}

float4 PSMain(PreviewVertex input) : SV_Target0
{
    if (u_WireOpacity > 0)
        return float4(0, 0, 0, u_WireOpacity);

    float3 n = input.normal * rsqrt(max(dot(input.normal, input.normal), 1e-8f));
    float3 v = normalize(input.view);
    float3 diffuse = 0.7790837f * u_PreviewAlbedo.rgb;
    float3 color = diffuse * u_PreviewAmbient;
    color += DirectLight(u_PreviewKey, n, v, diffuse) * u_KeyColor.rgb;
    color += DirectLight(u_PreviewFill, n, v, diffuse) * u_FillColor.rgb;
    return float4(color, 1);
}
