#ifndef BAM_FOG_HLSLI
#define BAM_FOG_HLSLI

struct FogData
{
    float3 FogColor;
    float FogDensity;
    float FogHeight;
    float FogHeightFalloff;
    float FogStartDistance;
    float FogEndDistance;
    uint FogType;
    float FogMaxOpacity;
    uint FogEnabled;
    float _pad;
};

float4 CalculateFog(FogData fog, float3 worldPosition, float3 cameraPosition)
{
    if (fog.FogEnabled == 0u)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);

    float3 ray = worldPosition - cameraPosition;
    float rayLength = length(ray);
    if (rayLength <= fog.FogStartDistance)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);

    float fogFactor = 0.0f;

	// 0: Linear (선형 거리 안개)
    if (fog.FogType == 0u)
    {
        float range = max(fog.FogEndDistance - fog.FogStartDistance, 0.001f);
        fogFactor = saturate((rayLength - fog.FogStartDistance) / range);
    }
	// 1: Exponential (지수 거리 안개)
    else if (fog.FogType == 1u)
    {
        float d = rayLength - fog.FogStartDistance;
        fogFactor = saturate(1.0f - exp(-d * fog.FogDensity));
    }
	// 2: ExponentialHeight (지수 높이 안개 - 고도 선적분)
    else if (fog.FogType == 2u)
    {
        float effectiveDist = rayLength - fog.FogStartDistance;
        float falloff = max(fog.FogHeightFalloff, 0.001f);
        float cameraHeightRel = cameraPosition.y - fog.FogHeight;
        float deltaY = ray.y * (effectiveDist / rayLength);

        float opticalDepth;
        if (abs(deltaY) > 0.001f)
        {
            opticalDepth = fog.FogDensity * exp(-falloff * cameraHeightRel) *
				(1.0f - exp(-falloff * deltaY)) / (falloff * deltaY) * effectiveDist;
        }
        else
        {
            opticalDepth = fog.FogDensity * exp(-falloff * cameraHeightRel) * effectiveDist;
        }
        fogFactor = saturate(1.0f - exp(-max(opticalDepth, 0.0f)));
    }

    fogFactor *= fog.FogMaxOpacity;
    return float4(fog.FogColor, fogFactor);
}

#ifndef BAM_FOG_NO_GLOBAL_BUFFER
cbuffer FogConstants : register(b0, space3)
{
    FogData gFogData;
};
float4 CalculateFog(float3 worldPosition, float3 cameraPosition)
{
    return CalculateFog(gFogData, worldPosition, cameraPosition);
}
#endif

#endif // BAM_FOG_HLSLI