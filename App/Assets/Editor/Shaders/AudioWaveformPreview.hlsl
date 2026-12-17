struct LineVertex
{
    float4 position : SV_Position;
    float opacity : TEXCOORD0;
};

LineVertex VSMain(float2 position : POSITION, float opacity : TEXCOORD0)
{
    LineVertex vertex;
    vertex.position = float4(position, 0, 1);
    vertex.opacity = opacity;
    return vertex;
}

float4 PSMain(LineVertex input) : SV_Target0
{
    return float4(1, 140.0 / 255.0, 0, input.opacity);
}
