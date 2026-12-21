#ifndef BAM_FOLIAGE_CARD_HLSLI
#define BAM_FOLIAGE_CARD_HLSLI

#include "common.hlsli"

float4 BuildGrassCardRoot(float3 normalCofactor, float packedColor)
{
	[branch] if (packedColor == 0.0f)
		return 0.0f;

	const float lengthSq = dot(normalCofactor, normalCofactor);
	const float3 up = lengthSq > 0.0f ? normalCofactor * rsqrt(lengthSq) : float3(0.0f, 1.0f, 0.0f);
	// 나무 식생(packedColor < 0)은 w=0으로 잔디 전용 경로를 비활성화하되, xyz에 상향 축을 남겨 뒷면 법선 반전을 막는다.
	if (packedColor < 0.0f)
		return float4(up, 0.0f);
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
	{
		// 나무 수관 잎 카드(grassRoot.xyz != 0)는 방사형 수관 법선을 이미 사용하므로 뒷면에서 부호를 뒤집지 않는다.
		if (dot(grassRoot.xyz, grassRoot.xyz) > 0.5f)
			return normal;
		return -normal;
	}
	// 뒷면도 위를 향하도록 상향 성분을 보존한다.
	return 2.0f * dot(normal, grassRoot.xyz) * grassRoot.xyz - normal;
}

float3 DecodeGrassRootAlbedo(float packedColor)
{
	const uint rgb = (uint)packedColor - 1u;
	return float3(rgb & 255u, (rgb >> 8u) & 255u, (rgb >> 16u) & 255u) / 255.0f;
}

// 지형 색으로 갈아 끼우지 않고, 잎의 상대 명암을 곱해 디테일을 남긴다.
float3 GrassRootToneAlbedo(float3 albedo, float3 rootAlbedo)
{
	const float3 luma = float3(0.2126f, 0.7152f, 0.0722f);
	return rootAlbedo * clamp(dot(albedo, luma) / max(dot(rootAlbedo, luma), 1e-4f), 0.5f, 1.5f);
}

// 인스턴스 원점의 해시(0~1). 덤불마다 다르고 프레임·카메라와 무관하다.
float GrassClumpVariation(float3 origin)
{
	uint h = asuint(origin.x) * 0x8da6b343u ^ asuint(origin.z) * 0xd8163841u ^ asuint(origin.y) * 0xcb1ab31fu;
	h ^= h >> 16u;
	h *= 0x7feb352du;
	h ^= h >> 15u;
	return (h >> 8u) * (1.0f / 16777216.0f);
}

// VS가 PS로 넘기는 덤불 변화: x 덤불 해시, y 마른 정도, z 밝기 폭(레이어 설정, 인스턴스 CustomData.zw).
float3 BuildGrassClumpVariation(float4x4 world, float4 customData)
{
	return float3(GrassClumpVariation(float3(world[0][3], world[1][3], world[2][3])), customData.zw);
}

// 덤불마다 밝기를 흔들고 해시 상위 35% 덤불을 뿌리의 지면색(ColorBake) 쪽으로 기울여 카펫처럼 균일한 인상을 줄인다.
void ApplyGrassClumpVariation(float4 grassRoot, float3 variation, inout float3 albedo)
{
	[branch] if (grassRoot.w <= 0.0f)
		return;

	const float dry = variation.y * smoothstep(0.65f, 1.0f, variation.x);
	albedo = lerp(albedo, GrassRootToneAlbedo(albedo, DecodeGrassRootAlbedo(grassRoot.w)), dry);
	albedo *= 1.0f + variation.z * (2.0f * frac(variation.x * 7.31f) - 1.0f);
}

void BlendGrassCardRoot(float4 grassRoot, float height, inout float3 albedo, inout float3 normal, inout float ao)
{
	[branch] if (grassRoot.w <= 0.0f)
		return;

	// 빽빽한 잔디 아래쪽은 이웃 잎에 가려 환경광을 덜 받는다. 뿌리 0.35에서 높이 0.6까지 1로 올린다.
	ao *= lerp(0.35f, 1.0f, smoothstep(0.0f, 0.6f, height));
	[branch] if (height >= 0.35f)
		return;

	const float weight = 1.0f - smoothstep(0.0f, 0.35f, height);
	albedo = lerp(albedo, GrassRootToneAlbedo(albedo, DecodeGrassRootAlbedo(grassRoot.w)), weight);
	// 법선을 반만 세운다. 다 세우면 뿌리가 지면처럼 해와 하늘빛을 정면으로 받아 가장 밝아진다.
	const float3 blendedNormal = lerp(normal, grassRoot.xyz, 0.5f * weight);
	normal = dot(blendedNormal, blendedNormal) > 1e-6f ? normalize(blendedNormal) : grassRoot.xyz;
}

// 텍스처 없는 절차적 3D 잔디 블레이드(BladeClump)에 중앙 주맥(Midrib)·평행 섬유맥(fwidth 주파수 감쇠)·큐티클 거칠기 구배를 부여한다.
void ApplyGrassBladeMicroDetail(float4 grassRoot, float2 uv, float height, float3 tangent,
	inout float3 albedo, inout float3 worldNormal, inout float roughness, inout float cavity)
{
	[branch] if (grassRoot.w <= 0.0f)
		return;

	const float crossU = uv.x * 2.0f - 1.0f;
	const float absU = abs(crossU);
	const float derivU = abs(ddx(crossU)) + abs(ddy(crossU));
	const float detailFade = 1.0f - smoothstep(0.05f, 0.22f, derivU);

	// 1. 중앙 주맥(Midrib) 및 가장자리 색조 구배: 주맥은 연한 황록색 관다발 톤, 가장자리는 엽록소 밀도를 높여 납작한 리본 인상을 없앤다.
	const float midrib = exp(-absU * 13.0f) * (1.0f - 0.45f * height);
	const float veins = sin(absU * 26.0f) * detailFade * (1.0f - absU * 0.6f);
	const float3 midribTint = albedo * float3(1.16f, 1.14f, 0.92f);
	albedo = lerp(albedo, midribTint, 0.42f * midrib);
	albedo *= 1.0f + 0.045f * veins - 0.06f * absU * absU;

	// 2. 횡단면 곡률 + 미세 평행맥 법선 섭동: 접선(블레이드 폭 방향)을 따라 둥근 단면과 주맥 능선 하이라이트를 만든다.
	const float3 orthoT = tangent - worldNormal * dot(tangent, worldNormal);
	const float orthoTLenSq = dot(orthoT, orthoT);
	if (orthoTLenSq > 1e-6f)
	{
		const float3 T = orthoT * rsqrt(orthoTLenSq);
		const float ridgeSlope = (crossU >= 0.0f ? 1.0f : -1.0f) * midrib * 0.22f * detailFade;
		const float veinSlope = cos(absU * 26.0f) * (crossU >= 0.0f ? 1.0f : -1.0f) * 0.06f * detailFade;
		worldNormal = normalize(worldNormal + T * (crossU * 0.24f + ridgeSlope + veinSlope));
	}

	// 3. 뿌리→끝단 왁스 큐티클 거칠기 구배 및 중앙 골 미세 Cavity
	roughness = clamp(roughness * lerp(1.12f, 0.76f, smoothstep(0.12f, 0.88f, height)) - 0.05f * midrib, 0.08f, 1.0f);
	cavity = clamp(cavity * (1.0f - 0.14f * midrib), 0.0f, 1.0f);
}

#endif
