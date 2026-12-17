struct VSInput
{
#if defined(NLS_SPIRV)
    [[vk::location(0)]]
#endif
    float2 Position : POSITION0;
#if defined(NLS_SPIRV)
    [[vk::location(1)]]
#endif
    float2 UV : TEXCOORD0;
#if defined(NLS_SPIRV)
    [[vk::location(2)]]
#endif
    float4 Color : TEXCOORD1;
#if defined(NLS_SPIRV)
    [[vk::location(3)]]
#endif
    float Sdf : TEXCOORD2;
};

struct VSOutput
{
    float4 Position : SV_Position;
    float2 UV : TEXCOORD0;
    float4 Color : TEXCOORD1;
    float Sdf : TEXCOORD2;
};

#if defined(NLS_SPIRV)
struct OverlayProjection
{
    float2 ProjectionScale;
    float2 ProjectionTranslate;
    float4 ClipRect;
    uint ClipIndex;
    uint3 ClipPadding;
    float EffectMode;
    float BlurRadius;
    float2 EffectPad;
    float4 EffectColor;
    float4 MaskRect;
    float4 MaskRadii;
    float4 MaskParams;
};

[[vk::push_constant]] ConstantBuffer<OverlayProjection> g_OverlayProjection;
#else
cbuffer OverlayProjection : register(b0, space0)
{
    float2 ProjectionScale;
    float2 ProjectionTranslate;
    float4 ClipRect;
    uint ClipIndex;
    uint3 ClipPadding;
    float EffectMode;
    float BlurRadius;
    float2 EffectPad;
    float4 EffectColor;
    float4 MaskRect;
    float4 MaskRadii;
    float4 MaskParams;
};
#endif

Texture2D FontAtlasTexture : register(t0, space0);
Texture2D<float4> ClipTexture : register(t0, space1);
SamplerState FontAtlasSampler : register(s1, space0);

VSOutput VSMain(VSInput input)
{
    VSOutput output;
#if defined(NLS_SPIRV)
    output.Position = float4(
        input.Position * g_OverlayProjection.ProjectionScale +
        g_OverlayProjection.ProjectionTranslate,
        0.0f,
        1.0f);
#else
    output.Position = float4(input.Position * ProjectionScale + ProjectionTranslate, 0.0f, 1.0f);
#endif
    output.UV = input.UV;
    output.Color = input.Color;
    output.Sdf = input.Sdf;
    return output;
}

float4 PSMain(VSOutput input) : SV_Target0
{
#if defined(NLS_SPIRV)
    const float effectMode = g_OverlayProjection.EffectMode;
    const float blurRadius = g_OverlayProjection.BlurRadius;
#else
    const float effectMode = EffectMode;
    const float blurRadius = BlurRadius;
#endif
    float4 sampled;
    if (effectMode > 1.5f && effectMode < 2.5f)
    {
        const float2 offset = float2(
#if defined(NLS_SPIRV)
            g_OverlayProjection.EffectPad.x,
            g_OverlayProjection.EffectPad.y
#else
            EffectPad.x,
            EffectPad.y
#endif
        ) / 1024.0f;
        const float4 source = FontAtlasTexture.Sample(FontAtlasSampler, input.UV + offset);
        const float4 samePixel = FontAtlasTexture.Sample(FontAtlasSampler, input.UV);
#if defined(NLS_SPIRV)
        sampled = g_OverlayProjection.EffectColor * source.a * (1.0f - samePixel.a);
#else
        sampled = EffectColor * source.a * (1.0f - samePixel.a);
#endif
    }
    else if (effectMode > 0.5f)
    {
        const float2 texel = blurRadius / 1024.0f;
        sampled = 0.0f;
        [unroll] for (int y = -1; y <= 1; ++y)
        {
            [unroll] for (int x = -1; x <= 1; ++x)
            {
                sampled += FontAtlasTexture.Sample(FontAtlasSampler, input.UV + float2(x, y) * texel);
            }
        }
        sampled *= (1.0f / 9.0f);
    }
    else
    {
        sampled = FontAtlasTexture.Sample(FontAtlasSampler, input.UV);
    }
#if defined(NLS_SPIRV)
    if (g_OverlayProjection.MaskParams.z > 0.5f && sampled.a < 0.5f)
        discard;
#else
    if (MaskParams.z > 0.5f && sampled.a < 0.5f)
        discard;
#endif
    float4 result;
    if (input.Sdf > 0.5f)
    {
        // SDFAA: threshold by the screen-space derivative of the distance so the
        // edge width stays constant as a sampling-size glyph is scaled to the
        // requested text size.
        const float distance = sampled.a;
        const float width = max(fwidth(distance), 1.0e-4f);
        const float alpha = saturate((distance - 0.5f) / width + 0.5f);
        result = float4(input.Color.rgb, input.Color.a * alpha);
    }
    else
    {
        result = input.Color * sampled;
    }

#if defined(NLS_SPIRV)
    const float maskMode = g_OverlayProjection.MaskParams.y;
    const float maskSoftness = g_OverlayProjection.MaskParams.x;
    const float4 maskRect = g_OverlayProjection.MaskRect;
    const float4 maskRadii = g_OverlayProjection.MaskRadii;
#else
    const float maskMode = MaskParams.y;
    const float maskSoftness = MaskParams.x;
    const float4 maskRect = MaskRect;
    const float4 maskRadii = MaskRadii;
#endif
    if (maskMode > 0.5f)
    {
        const float2 center = (maskRect.xy + maskRect.zw) * 0.5f;
        const float2 halfSize = (maskRect.zw - maskRect.xy) * 0.5f;
        const float2 local = input.Position.xy - center;
        float corner = local.x < 0.0f
            ? (local.y < 0.0f ? maskRadii.x : maskRadii.w)
            : (local.y < 0.0f ? maskRadii.y : maskRadii.z);
        corner = min(corner, min(halfSize.x, halfSize.y));
        const float2 q = abs(local) - halfSize + corner;
        const float distance = length(max(q, 0.0f)) + min(max(q.x, q.y), 0.0f) - corner;
        const float softness = max(maskSoftness, 0.5f);
        float coverage = smoothstep(-softness, softness, distance);
        if (maskMode > 1.5f)
            coverage = 1.0f - coverage;
        result.a *= coverage;
    }
    return result;
}
