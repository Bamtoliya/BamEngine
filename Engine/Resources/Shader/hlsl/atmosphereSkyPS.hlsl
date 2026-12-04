#include "common.hlsli"
#include "atmosphereSkyRadiance.hlsli"

struct PS_INPUT
{
    float4 Position     : SV_POSITION;
    float3 Direction    : TEXCOORD0;
};

float4 main(PS_INPUT input) : SV_TARGET
{
    bool tracedAtmosphere;
    const float3 color = EvaluateAtmosphereSky(normalize(input.Direction), commonData.CameraPos,
        commonData.Time, input.Position.xy, tracedAtmosphere);
    if (!tracedAtmosphere) return float4(color, 1.0f);

    // ACES approximate tonemapping for the displayed sky.
    const float3 a = color * (color + 0.0245786f) - 0.000090537f;
    const float3 b = color * (0.983729f * color + 0.4329510f) + 0.238081f;
    return float4(saturate(a / b), 1.0f);
}
