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
    // 선형 HDR 그대로 기록한다. 톤매핑은 후처리 한 곳에서만 한다(skyIblCaptureCS와 같은 계약). 16비트 부동소수 한계로만 자른다.
    return float4(clamp(color, 0.0f, 65000.0f), 1.0f);
}
