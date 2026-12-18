#ifndef BAM_DECAL_PROJECTION_HLSLI
#define BAM_DECAL_PROJECTION_HLSLI
// 디퍼드 데칼 PS 공용(decalPS, 셰이더 그래프 데칼 도메인). 화면 픽셀의 G-Buffer 표면을 데칼 상자 공간으로 옮긴다.
// 픽셀 셰이더 전용(ddx·discard). decal.hlsli의 gDecal을 읽는다.
#include "shading_flags.hlsli"
#include "decal.hlsli"
#include "worldPosition.hlsli"

// 깊이가 끊기는 픽셀은 이웃과 텍스처 좌표가 크게 달라 가장 작은 밉을 고른다. 한 픽셀이 텍스처의 이 비율을 넘게
// 건너뛰지 않도록 기울기를 자른다. 측정 전 시작값이다.
static const float MAX_UV_GRADIENT = 0.05f;

float2 ClampDecalGradient(float2 gradient)
{
	const float len = length(gradient);
	return len > MAX_UV_GRADIENT ? gradient * (MAX_UV_GRADIENT / len) : gradient;
}

struct DecalPixel
{
	float3 WorldPos;
	float3 SurfaceNormal; // 데칼을 그리기 전 표면 법선
	float3 Tangent;       // 표면 위에 펼친 데칼 x축(법선 맵 접선 공간)
	float3 Bitangent;
	float2 UV;            // 스케일·오프셋을 적용한 데칼 UV
	float2 UVDx;          // 자른 기울기
	float2 UVDy;
	float Fade;           // 각도·깊이 페이드 × 데칼 불투명도
};

// 상자 밖, 데칼을 받지 않는 표면, 페이드가 0인 픽셀은 버린다. 기울기는 버리기 전에 모든 픽셀에서 구한다.
DecalPixel ProjectDecalPixel(int2 pixel, Texture2D<float> depthMap, Texture2D normalCopy)
{
	DecalPixel result;
	uint dw = 1u, dh = 1u;
	depthMap.GetDimensions(dw, dh);
	const float ndcDepth = depthMap.Load(int3(pixel, 0));
	result.WorldPos = ReconstructWorldPositionFromPixel(pixel, 1.0f / float2(max(dw, 1u), max(dh, 1u)), ndcDepth);
	const float4 normalSample = normalCopy.Load(int3(pixel, 0));
	const float3 local = mul(gDecal.WorldToBox, float4(result.WorldPos, 1.0f)).xyz;

	const float2 baseUV = float2(local.x + 0.5f, 0.5f - local.y);
	result.UV = baseUV * gDecal.UVScaleOffset.xy + gDecal.UVScaleOffset.zw;
	result.UVDx = ClampDecalGradient(ddx(result.UV));
	result.UVDy = ClampDecalGradient(ddy(result.UV));

	// 비어 있는 픽셀(하늘 깊이·법선 0)과 데칼을 받지 않는 표면은 플래그가 없다.
	const uint shadingData = UnpackShadingData(normalSample.a);
	if (ndcDepth >= 0.99999f || (shadingData & FLAG_RECEIVE_DECALS) == 0u || any(abs(local) > 0.5f))
		discard;

	result.SurfaceNormal = normalize(normalSample.rgb * 2.0f - 1.0f);
	const float cosAngle = abs(dot(result.SurfaceNormal, gDecal.AxisZ));
	const float fadeWidth = gDecal.AngleFadeRange.y - gDecal.AngleFadeRange.x;
	float angleFade = cosAngle >= gDecal.AngleFadeRange.x ? 1.0f : 0.0f;
	if (fadeWidth > 1e-5f)
	{
		const float t = saturate((cosAngle - gDecal.AngleFadeRange.x) / fadeWidth);
		angleFade = t * t * (3.0f - 2.0f * t);
	}

	const float depthWidth = saturate(gDecal.DepthFade) * 0.5f;
	const float distanceToEnd = 0.5f - abs(local.z);
	const float depthFade = depthWidth > 1e-5f ? saturate(distanceToEnd / depthWidth) : 1.0f;

	result.Fade = angleFade * depthFade * gDecal.Opacity;
	if (result.Fade <= 0.0f)
		discard;

	// 표면 법선 위에 데칼 축을 펼친 접선 공간
	float3 tangent = gDecal.AxisX - dot(gDecal.AxisX, result.SurfaceNormal) * result.SurfaceNormal;
	tangent = dot(tangent, tangent) > 1e-6f ? normalize(tangent) : normalize(cross(result.SurfaceNormal, gDecal.AxisZ));
	float3 bitangent = cross(result.SurfaceNormal, tangent);
	if (dot(bitangent, gDecal.AxisY) < 0.0f)
		bitangent = -bitangent;
	result.Tangent = tangent;
	result.Bitangent = bitangent;
	return result;
}

// 접선 공간 법선을 데칼 픽셀의 월드 법선으로 옮긴다. 0에 가까우면 표면 법선을 돌려준다.
float3 DecalTangentToWorld(DecalPixel decal, float3 tangentNormal, out bool valid)
{
	const float3 mapped = tangentNormal.x * decal.Tangent + tangentNormal.y * decal.Bitangent + tangentNormal.z * decal.SurfaceNormal;
	valid = dot(mapped, mapped) > 1e-6f;
	return valid ? normalize(mapped) : decal.SurfaceNormal;
}

#endif
