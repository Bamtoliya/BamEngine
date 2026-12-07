#ifndef BAM_TRANSMISSION_HLSLI
#define BAM_TRANSMISSION_HLSLI

// 두께 있는 반투명 표면(G9)의 굴절·흡수. 셰이더 그래프 반투명 생성 PS가 쓴다.

// 굴절 광선을 thickness(m)만큼 진행한 점을 화면에 투영한 UV. ior 1 또는 두께 0이면 screenUV 그대로, 전반사면 굴절하지 않는다.
// N은 시선 쪽을 향한 법선, V는 표면에서 카메라로 가는 단위 벡터다.
float2 RefractedScreenUV(float3 worldPos, float3 N, float3 V, float ior, float thickness, float4x4 viewProjection, float2 screenUV)
{
    if (thickness <= 0.0f)
        return screenUV;
    const float3 R = refract(-V, N, 1.0f / max(ior, 1.0f));
    if (dot(R, R) < 1e-6f)
        return screenUV;
    const float4 clip = mul(viewProjection, float4(worldPos + R * thickness, 1.0f));
    if (clip.w <= 1e-4f)
        return screenUV;
    return clip.xy / clip.w * float2(0.5f, -0.5f) + 0.5f;
}

// Beer 법칙 투과율. absorptionColor는 1cm를 지난 빛이 남기는 색의 근사(흰색 = 흡수 없음): exp(-(1 - c) * 두께(cm)).
float3 BeerTransmittance(float3 absorptionColor, float thickness)
{
    return exp(-(1.0f - saturate(absorptionColor)) * max(thickness, 0.0f) * 100.0f);
}

#endif
