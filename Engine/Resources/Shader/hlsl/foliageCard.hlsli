#ifndef BAM_FOLIAGE_CARD_HLSLI
#define BAM_FOLIAGE_CARD_HLSLI

#include "common.hlsli"

float4 BuildGrassCardRoot(float3 normalCofactor, float packedColor)
{
	[branch] if (packedColor <= 0.0f)
		return 0.0f;

	const float lengthSq = dot(normalCofactor, normalCofactor);
	const float3 up = lengthSq > 0.0f ? normalCofactor * rsqrt(lengthSq) : float3(0.0f, 1.0f, 0.0f);
	return float4(up, packedColor);
}

// 뿌리 0, 끝 1인 잔디 높이. 모델 잔디는 CustomData.xy(부품 최소 Y, 1/높이)로 로컬 Y를 정규화하고, 카드는 fallback(UV.y 또는 로컬 Y)을 쓴다.
float GrassHeight(float localY, float4 customData, float fallback)
{
	return customData.y > 0.0f ? saturate((localY - customData.x) * customData.y) : fallback;
}

float4 GrassCardMaterialColor(float4 vertexColor, float packedColor)
{
	// 카드 정점 알파는 바람 가중치다. 머티리얼의 알파 판정에는 쓰지 않는다.
	if (packedColor > 0.0f)
		vertexColor.a = 1.0f;
	return vertexColor;
}

float GrassCardCombinedFade(float distanceFade, float3 worldPosition, float4 grassRoot)
{
	[branch] if (grassRoot.w == 0.0f)
		return distanceFade;

	// 편향된 셰이딩 법선 대신 실제 래스터라이즈된 삼각형의 면을 사용한다.
	const float3 face = cross(ddx(worldPosition), ddy(worldPosition));
	const bool orthographic = abs(commonData.Projection[3][3]) > 0.5f;
	const float3 view = orthographic
		? float3(commonData.InvView[0][2], commonData.InvView[1][2], commonData.InvView[2][2])
		: commonData.CameraPos - worldPosition;
	const float cosine = abs(dot(face, view)) * rsqrt(max(dot(face, face), 1e-30f)) * rsqrt(max(dot(view, view), 1e-12f));
	const float coverage = smoothstep(0.03f, 0.20f, cosine);
	return 1.0f - (1.0f - distanceFade) * coverage;
}

float3 GrassCardFacingNormal(float3 normal, float4 grassRoot, bool isFrontFace)
{
	if (isFrontFace)
		return normal;
	if (grassRoot.w == 0.0f)
		return -normal;
	// 뒷면도 위를 향하도록 상향 성분을 보존한다.
	return 2.0f * dot(normal, grassRoot.xyz) * grassRoot.xyz - normal;
}

void BlendGrassCardRoot(float4 grassRoot, float height, inout float3 albedo, inout float3 normal, inout float ao)
{
	[branch] if (grassRoot.w <= 0.0f)
		return;

	// 빽빽한 잔디 아래쪽은 이웃 잎에 가려 환경광을 덜 받는다. 뿌리 0.35에서 높이 0.6까지 1로 올린다.
	ao *= lerp(0.35f, 1.0f, smoothstep(0.0f, 0.6f, height));
	[branch] if (height >= 0.35f)
		return;

	const uint rgb = (uint)grassRoot.w - 1u;
	const float3 rootAlbedo = float3(rgb & 255u, (rgb >> 8u) & 255u, (rgb >> 16u) & 255u) / 255.0f;
	const float weight = 1.0f - smoothstep(0.0f, 0.35f, height);
	// 지형 색으로 갈아 끼우지 않고, 카드의 상대 명암을 곱해 줄기 디테일을 남긴다.
	const float3 luma = float3(0.2126f, 0.7152f, 0.0722f);
	const float detail = clamp(dot(albedo, luma) / max(dot(rootAlbedo, luma), 1e-4f), 0.5f, 1.5f);
	albedo = lerp(albedo, rootAlbedo * detail, weight);
	// 법선을 반만 세운다. 다 세우면 뿌리가 지면처럼 해와 하늘빛을 정면으로 받아 가장 밝아진다.
	const float3 blendedNormal = lerp(normal, grassRoot.xyz, 0.5f * weight);
	normal = dot(blendedNormal, blendedNormal) > 1e-6f ? normalize(blendedNormal) : grassRoot.xyz;
}

#endif
