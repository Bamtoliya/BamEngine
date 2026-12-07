#ifndef BAM_SHADING_MODEL_EXAMPLE_HLSLI
#define BAM_SHADING_MODEL_EXAMPLE_HLSLI

// 프로젝트 셰이딩 모델(G13) 예시이자 lightingPS 훅의 컴파일 검사(shadingModelExamplePS.hlsl).
// 프로젝트는 이 파일을 본떠 Project://Shader/hlsl/projectShadingModels.hlsli를 만든다.
// 모델 8 = 감싸는 확산광(Wrap Lighting, RT5 r = 감싸기 0~1, 0이면 Lambert). 정반사는 없다. 9~15는 DefaultLit 식으로 그린다.

float3 ProjectDirectLight(uint model, ProjectShadingInput s, Light light, float shadowFactor)
{
    if (model != 8u)
        return CalcLight(light, s.WorldPosition, s.Normal, s.ViewDirection, s.Albedo, s.Roughness, s.Metallic, s.F0, float3(1.0f, 1.0f, 1.0f)) * shadowFactor;

    float3 lightDirection;
    float attenuation;
    if (!HasLightFlag(light.PackedFlags, LIGHT_FLAG_AFFECT_DIFFUSE) || !GetLightIncidence(light, s.WorldPosition, lightDirection, attenuation))
        return float3(0.0f, 0.0f, 0.0f);
    const float wrap = saturate(s.ShadingData.r);
    const float diffuse = saturate((dot(s.Normal, lightDirection) + wrap) / (1.0f + wrap));
    return s.Albedo / PI * light.Color * light.Intensity * attenuation * diffuse * shadowFactor;
}

void ProjectAmbientLight(uint model, ProjectShadingInput s, inout float3 diffuseIBL, inout float3 specularIBL)
{
    if (model == 8u)
        specularIBL = float3(0.0f, 0.0f, 0.0f);
}

#endif
