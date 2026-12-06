#ifndef BAM_SPECULAR_AA_HLSLI
#define BAM_SPECULAR_AA_HLSLI

// 픽셀 셰이더 전용(화면 미분 사용). 컴퓨트 셰이더가 포함하는 shading_flags.hlsli와 분리해 둔다.
// 기하 스펙큘러 AA(Tokuyoshi·Kaplanyan 2019): 한 픽셀 안 법선 변화량만큼 GGX 거칠기를 키워 먼 노멀 디테일의 하이라이트 반짝임을 줄인다.
// 이 엔진의 GGX는 alpha = roughness²(DistributionGGX의 a2 = roughness⁴)이므로 alpha² 공간에서 더하고 되돌린다.
// 화면 미분을 쓰므로 G-Buffer 픽셀 셰이더에서 출력 직전(최종 법선·거칠기)에 호출한다.
float ApplySpecularAntiAliasing(float roughness, float3 worldNormal)
{
	const float SCREEN_VARIANCE = 0.25f; // 픽셀 필터 분산
	const float MAX_KERNEL = 0.18f;      // 과도한 흐림을 막는 상한
	const float3 dndu = ddx(worldNormal);
	const float3 dndv = ddy(worldNormal);
	const float kernel = min(2.0f * SCREEN_VARIANCE * (dot(dndu, dndu) + dot(dndv, dndv)), MAX_KERNEL);
	const float alpha2 = roughness * roughness * roughness * roughness;
	return clamp(sqrt(sqrt(saturate(alpha2 + kernel))), 0.04f, 1.0f);
}

#endif
