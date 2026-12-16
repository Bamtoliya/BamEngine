#include "common.hlsli"
#include "shading_flags.hlsli"
#include "foliageCard.hlsli"
#include "surfaceWetness.hlsli"
#include "surfaceAccumulation.hlsli"

// Phase 4-B: 8x8 반구 8면체 임포스터(Octahedral Impostor) G-Buffer 픽셀 셰이더.
// GBufferVS + GetFoliageWorldMatrix(QuadMesh 빌보드)와 함께 사용하며,
// t0(Albedo+Alpha 8x8 아틀라스)와 t1(World Normal 8x8 아틀라스)의 가장 가까운 3개 셀을 무게중심 보간한다.

struct PS_INPUT
{
	float4 Position : SV_POSITION;
	float3 WorldPos : WORLD_POSITION;
	float3 Normal : NORMAL;
	float2 TexCoord : TEXCOORD0;
	float3 Tangent : TANGENT;
	float4 Color : COLOR0;
	nointerpolation float PickingId : TEXCOORD5;
	nointerpolation float NoDecals : TEXCOORD6;
	nointerpolation float DistanceFade : TEXCOORD8;
	nointerpolation float4 GrassRoot : TEXCOORD9;
	float CardHeight : TEXCOORD10;
	nointerpolation float3 GrassVariation : TEXCOORD11;
};

struct PS_OUTPUT
{
	float4 Diffuse : SV_TARGET0;
	float4 Normal : SV_TARGET1;
	float4 PBR : SV_TARGET2;
	float4 Emission : SV_TARGET3;
	float4 Position : SV_TARGET4;
	float4 ShadingData : SV_TARGET5;
};

struct MaterialConstants
{
	uint   materialFlags;
	float  roughness;
	float  metallic;
	float  cavity;
	float4 baseColor;
	float3 emissiveColor;
	float  ao;
	float3 shadingParams;
	float  specularLevel;
};
ConstantBuffer<MaterialConstants> gMaterial : register(b0, space3);

Texture2D albedoAtlas : register(t0, space1); // RGB: Albedo, A: Alpha (8x8 Hemi-Octahedron)
Texture2D normalAtlas : register(t1, space1); // RGB: World Normal [0,1], A: AO
SamplerState materialSampler : register(s0, space1);

static const float IMPOSTOR_GRID = 8.0f;

// 반구(y >= 0) 방향 벡터 -> 8면체 UV [0, 1]^2 (Ryan Brucks Hemi-Octahedron 매핑)
float2 EncodeHemiOctahedron(float3 dir)
{
	dir.y = max(dir.y, 0.0f);
	const float l1 = abs(dir.x) + abs(dir.y) + abs(dir.z);
	const float3 oct = dir / max(l1, 1e-5f);
	const float2 uv = float2(oct.x + oct.z, oct.x - oct.z);
	return uv * 0.5f + 0.5f;
}

float2 ComputeCellUV(float2 cellIndex, float2 localUV)
{
	// 셀 경계 블리딩 방지를 위해 0.5 텍셀(256px 기준 ~0.002) 안쪽으로 클램프
	const float2 clamped = clamp(localUV, float2(0.002f, 0.002f), float2(0.998f, 0.998f));
	return (cellIndex + clamped) / IMPOSTOR_GRID;
}

PS_OUTPUT main(PS_INPUT input)
{
	PS_OUTPUT output;

	// LOD 교차 페이드·거리 페이드 디더링(기존 빌보드와 동일 규칙)
	if (input.DistanceFade != 0.0f)
	{
		const float dither = InterleavedGradientNoise(input.Position.xy);
		if (input.DistanceFade > 0.0f)
		{
			if (dither < input.DistanceFade) clip(-1);
		}
		else
		{
			if (dither >= (1.0f + input.DistanceFade)) clip(-1);
		}
	}

	// 인스턴스 수평 회전(Yaw) 기저 복원(GBufferVS가 GrassVariation에 lx.xy, detSign을 전달)
	const float2 lxRaw = input.GrassVariation.xy;
	const float lxLenSq = dot(lxRaw, lxRaw);
	const float2 lx = lxLenSq > 1e-4f ? (lxRaw * rsqrt(lxLenSq)) : float2(1.0f, 0.0f);
	const float detSign = input.GrassVariation.z < 0.0f ? -1.0f : 1.0f;
	const float2 lz = float2(-lx.y, lx.x) * detSign;

	const float3 viewDirWorld = normalize(commonData.CameraPos.xyz - input.WorldPos);
	const float3 viewDirLocal = float3(dot(viewDirWorld.xz, lx), viewDirWorld.y, dot(viewDirWorld.xz, lz));
	const float2 octUV = saturate(EncodeHemiOctahedron(viewDirLocal));
	const float2 gridPos = octUV * (IMPOSTOR_GRID - 1.0f);
	const float2 cellBase = floor(gridPos);
	const float2 f = frac(gridPos);

	// 8면체 그리드 셀 내부의 삼각형 3꼭짓점과 무게중심 가중치
	float2 cell0 = cellBase;
	float2 cell1 = min(cellBase + float2(1.0f, 1.0f), float2(IMPOSTOR_GRID - 1.0f, IMPOSTOR_GRID - 1.0f));
	float2 cell2;
	float3 w;
	if (f.x >= f.y)
	{
		cell2 = min(cellBase + float2(1.0f, 0.0f), float2(IMPOSTOR_GRID - 1.0f, IMPOSTOR_GRID - 1.0f));
		w = float3(1.0f - f.x, f.y, f.x - f.y);
	}
	else
	{
		cell2 = min(cellBase + float2(0.0f, 1.0f), float2(IMPOSTOR_GRID - 1.0f, IMPOSTOR_GRID - 1.0f));
		w = float3(1.0f - f.y, f.x, f.y - f.x);
	}

	// 3셀 선형 블렌딩의 삼중 잔상(블러)을 줄이기 위해 무게중심 가중치를 샤프닝한다.
	const float3 wSharp = w * w * sqrt(max(w, 1e-5f));
	w = wSharp / max(wSharp.x + wSharp.y + wSharp.z, 1e-5f);

	const float2 uv0 = ComputeCellUV(cell0, input.TexCoord);
	const float2 uv1 = ComputeCellUV(cell1, input.TexCoord);
	const float2 uv2 = ComputeCellUV(cell2, input.TexCoord);

	// 아틀라스 인접 셀 밉 블리드(세로 실선 아티팩트) 차단을 위해 SampleGrad의 최대 기울기를 셀 내부로 제한한다.
	const float maxGrad = 0.03f / IMPOSTOR_GRID;
	const float2 gradX = clamp(ddx(input.TexCoord) / IMPOSTOR_GRID, -maxGrad, maxGrad);
	const float2 gradY = clamp(ddy(input.TexCoord) / IMPOSTOR_GRID, -maxGrad, maxGrad);

	const float4 a0 = albedoAtlas.SampleGrad(materialSampler, uv0, gradX, gradY);
	const float4 a1 = albedoAtlas.SampleGrad(materialSampler, uv1, gradX, gradY);
	const float4 a2 = albedoAtlas.SampleGrad(materialSampler, uv2, gradX, gradY);
	const float alpha = a0.a * w.x + a1.a * w.y + a2.a * w.z;

	const float alphaCutoff = 0.42f;
	if (alpha < alphaCutoff)
		clip(-1);

	const float alphaSum = max(alpha, 1e-4f);
	const float3 albedoRgb = (a0.rgb * a0.a * w.x + a1.rgb * a1.a * w.y + a2.rgb * a2.a * w.z) / alphaSum;

	float3 worldNormal = normalize(input.Normal);
	[branch]
	if (gMaterial.materialFlags & FLAG_HAS_NORMAL_MAP)
	{
		const float4 n0 = normalAtlas.SampleGrad(materialSampler, uv0, gradX, gradY);
		const float4 n1 = normalAtlas.SampleGrad(materialSampler, uv1, gradX, gradY);
		const float4 n2 = normalAtlas.SampleGrad(materialSampler, uv2, gradX, gradY);
		const float3 nBlend = (n0.rgb * a0.a * w.x + n1.rgb * a1.a * w.y + n2.rgb * a2.a * w.z) / alphaSum;
		const float3 localNormal = nBlend * 2.0f - 1.0f;
		const float lenSq = dot(localNormal, localNormal);
		if (lenSq > 1e-4f)
		{
			const float3 nLoc = localNormal * rsqrt(lenSq);
			// 로컬 공간에서 구운 법선을 인스턴스 Yaw 회전으로 월드 공간에 복원한다.
			const float2 nWorldXZ = lx * nLoc.x + lz * nLoc.z;
			worldNormal = normalize(float3(nWorldXZ.x, nLoc.y, nWorldXZ.y));
		}
	}

	// 3D 나무(UseSphericalCanopyNormals)와 태양·하늘광 밝기 톤을 맞추기 위해 구형 수관 법선(+Y 상향 바이어스 포함)을 78% 블렌딩한다.
	const float3 billRight = normalize(input.Tangent);
	const float3 billFront = normalize(input.Normal);
	const float3 billUp = normalize(cross(billRight, billFront));
	const float2 sphereXY = float2(input.TexCoord.x * 2.0f - 1.0f, 1.0f - input.TexCoord.y * 2.0f);
	const float sphereZ = sqrt(max(1.0f - dot(sphereXY, sphereXY), 0.05f));
	const float3 canopyNormal = normalize(billRight * sphereXY.x + billUp * sphereXY.y + billFront * sphereZ + float3(0.0f, 0.20f, 0.0f));
	worldNormal = normalize(lerp(worldNormal, canopyNormal, 0.65f));

	uint shadingModel = GetMaterialShadingModel(gMaterial.materialFlags);
	float3 shadingParams = gMaterial.shadingParams;
	float3 finalAlbedo = albedoRgb * gMaterial.baseColor.rgb;
	float finalRoughness = gMaterial.roughness;
	float finalMetallic = gMaterial.metallic;
	float3 finalEmission = gMaterial.emissiveColor;

	ApplySurfaceWetness(finalAlbedo, finalRoughness, finalMetallic, input.WorldPos, worldNormal);
	// 원경 임포스터 나무는 구형 수관 법선 특성상 3D 나무보다 상단 적설이 적게 잡히므로 상단 UV 바이어스를 부여한다.
	const float canopyTopBias = (1.0f - input.TexCoord.y) * 0.42f;
	ApplySurfaceAccumulation(input.WorldPos, worldNormal, finalAlbedo, finalRoughness, finalMetallic,
		finalEmission, shadingModel, shadingParams, 1.0f, canopyTopBias, true, 1.0f - input.TexCoord.y);

	// 원거리 임포스터 쿼드는 겹침에 의한 SSAO 과다 차폐를 막기 위해 FLAG_APPLY_SSAO를 제외한다.
	const uint meshFlags = FLAG_RECEIVE_SHADOWS | FLAG_FOLIAGE_TRANSMISSION
		| (input.NoDecals > 0.5f ? 0u : FLAG_RECEIVE_DECALS);

	output.Diffuse = float4(finalAlbedo, 1.0f);
	output.Normal = float4(worldNormal * 0.5f + 0.5f, PackShadingData(shadingModel, meshFlags));
	output.PBR = float4(finalRoughness, finalMetallic, gMaterial.cavity, gMaterial.ao);
	output.Emission = float4(finalEmission, 1.0f);
	output.Position = float4(input.WorldPos, input.PickingId);
	output.ShadingData = float4(shadingParams, gMaterial.specularLevel);
	return output;
}
