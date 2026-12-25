// Virtual Shadow Map per-tile depth clear vertex shader (depth = 1.0 across active 128x128 viewport/scissor).
float4 main(uint vertexID : SV_VertexID) : SV_POSITION
{
    const float2 uv = float2((vertexID << 1) & 2, vertexID & 2);
    return float4(uv * 2.0f - 1.0f, 1.0f, 1.0f);
}
