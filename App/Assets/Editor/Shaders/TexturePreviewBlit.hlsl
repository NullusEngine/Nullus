Texture2D<float4> Source : register(t0, space2);
SamplerState SampleSource : register(s0, space2);

struct PreviewVertex
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

PreviewVertex VSMain(uint id : SV_VertexID)
{
    PreviewVertex output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.position = float4(output.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return output;
}

float4 PSMain(PreviewVertex input) : SV_Target0
{
    return Source.Sample(SampleSource, input.uv);
}

// Offscreen blending and resampling store coverage-weighted RGB. The UI and PNG expect straight alpha.
float4 PSResolve(PreviewVertex input) : SV_Target0
{
    float4 sampleColor = Source.Sample(SampleSource, input.uv);
    return sampleColor.a > 0.0 ? float4(sampleColor.rgb / sampleColor.a, sampleColor.a) : 0.0;
}
