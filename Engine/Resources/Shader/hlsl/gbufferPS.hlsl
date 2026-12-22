#include "shading_flags.hlsli"
#include "specularAA.hlsli"
#include "normalMapDecode.hlsli"
#include "foliageCard.hlsli"
#include "surfaceWetness.hlsli"
#include "surfaceAccumulation.hlsli"
#include "anisotropy.hlsli"
#ifdef BAM_GBUFFER_PARALLAX
#include "parallaxOcclusion.hlsli"
#endif

struct PS_INPUT
{
	float4 Position : SV_POSITION;
	float3 WorldPos : WORLD_POSITION;
	float3 Normal : NORMAL;
	float2 TexCoord : TEXCOORD0;
	float3 Tangent : TANGENT;
	float4 Color : COLOR0;
	nointerpolation float PickingId : TEXCOORD5;
	nointerpolation float NoDecals : TEXCOORD6; // 1이면 FLAG_RECEIVE_DECALS를 뺀다
	nointerpolation float DistanceFade : TEXCOORD8;
	nointerpolation float4 GrassRoot : TEXCOORD9;
	float CardHeight : TEXCOORD10; // 뿌리 0, 끝 1(카드는 UV.y, 모델 잔디는 정규화한 로컬 Y)
	nointerpolation float3 GrassVariation : TEXCOORD11; // 덤불 해시, 마른 정도, 밝기 폭
};

struct PS_OUTPUT
{
	float4 Diffuse : SV_TARGET0;
	float4 Normal : SV_TARGET1;
	float4 PBR : SV_TARGET2;
	float4 Emission : SV_TARGET3;
	float  Picking : SV_TARGET4;
	float4 ShadingData : SV_TARGET5;
};

// ── 머티리얼 상수 버퍼 (Space 3, b0 / RHI Slot 2) ──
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
#ifdef BAM_GBUFFER_PARALLAX
	float  ParallaxDepth; // offset 64; MaterialBufferLayout supplies an 80-byte buffer
#endif
};

ConstantBuffer<MaterialConstants> gMaterial : register(b0, space3);

// ── 머티리얼 텍스처 슬롯 (Space 1) ──
Texture2D diffuseMap  : register(t0, space1); // Base Color (Albedo)
Texture2D normalMap   : register(t1, space1); // Tangent Space Normal Map
Texture2D pbrMap      : register(t2, space1); // R: Roughness, G: Metallic, B: Cavity, A: AO
Texture2D emissiveMap : register(t3, space1); // Emission RGB
// 분리 데이터 맵(BC4 선형, R만 사용). 샘플러는 공용 s0.
Texture2D roughnessMap : register(t7, space1);
Texture2D metallicMap  : register(t8, space1);
Texture2D aoMap        : register(t9, space1);
Texture2D cavityMap    : register(t10, space1);
#ifdef BAM_GBUFFER_PARALLAX
Texture2D heightMap : register(t4, space1); // R: Linear Height
SamplerState heightSampler : register(s4, space1);
#endif

SamplerState materialSampler : register(s0, space1);
#ifdef BAM_GBUFFER_PARALLAX
#define SAMPLE_SURFACE(map) map.SampleGrad(materialSampler, surfaceUv, uvDx, uvDy)
#else
#define SAMPLE_SURFACE(map) map.Sample(materialSampler, input.TexCoord)
#endif

PS_OUTPUT main(PS_INPUT input, bool isFrontFace : SV_IsFrontFace)
{
#ifdef BAM_GBUFFER_PARALLAX
	const float2 uvDx = ddx(input.TexCoord);
	const float2 uvDy = ddy(input.TexCoord);
#endif
	const float fade = GrassCardCombinedFade(input.DistanceFade, input.WorldPos, input.GrassRoot);
	if (IsDistanceFadeDiscarded(fade, input.Position.xy))
		discard;

	PS_OUTPUT output;
	float3 N = normalize(GrassCardFacingNormal(input.Normal, input.GrassRoot, isFrontFace));

#ifdef BAM_GBUFFER_PARALLAX
	float2 surfaceUv = input.TexCoord;
	[branch] if ((gMaterial.materialFlags & FLAG_HAS_PARALLAX_HEIGHT) != 0u && gMaterial.ParallaxDepth > 0.0f)
	{
		const float3 orthoTangent = input.Tangent - dot(input.Tangent, N) * N;
		const float3 viewOffset = commonData.CameraPos - input.WorldPos;
		if (dot(orthoTangent, orthoTangent) > 1e-6f && dot(viewOffset, viewOffset) > 1e-6f)
		{
			const float3 T = normalize(orthoTangent);
			const float3 V = normalize(viewOffset);
			const float3 viewTangent = float3(dot(V, T), dot(V, cross(N, T)), dot(V, N));
			surfaceUv = TraceParallaxUV(heightMap, heightSampler, surfaceUv, uvDx, uvDy, viewTangent, gMaterial.ParallaxDepth);
		}
	}
#endif

	// 1. Albedo (Diffuse)
	float4 vertexColor = GrassCardMaterialColor(input.Color, input.GrassRoot.w);
	float4 diffuse = gMaterial.baseColor * vertexColor;
	[branch]
	if ((gMaterial.materialFlags & FLAG_HAS_DIFFUSE_MAP) != 0u)
	{
		diffuse *= SAMPLE_SURFACE(diffuseMap);
	}
	if (diffuse.a < GetAlphaDiscardThreshold(gMaterial.materialFlags))
		discard;

	// 2. 법선 계산 (Normal)
	float3 worldNormal = N;
	[branch]
	if ((gMaterial.materialFlags & FLAG_HAS_NORMAL_MAP) != 0u)
	{
		float3 T = normalize(input.Tangent - dot(input.Tangent, N) * N);
		float3 B = cross(N, T);
		float3x3 TBN = float3x3(T, B, N);

		const float3 normalSample = SAMPLE_SURFACE(normalMap).xyz;
		float3 tangentNormal;
		if (TryDecodeTangentNormal(normalSample, IsBC5MaterialTexture(gMaterial.materialFlags, 1u), tangentNormal))
			worldNormal = normalize(mul(tangentNormal, TBN));
	}

	// 3. PBR 속성 (Roughness, Metallic, Cavity, AO)
	float roughness = clamp(gMaterial.roughness, 0.04f, 1.0f);
	float metallic = saturate(gMaterial.metallic);
	float cavity = clamp(gMaterial.cavity, 0.0f, 1.0f);
	float ao = clamp(gMaterial.ao, 0.0f, 1.0f);
	[branch]
	if ((gMaterial.materialFlags & FLAG_HAS_PBR_MAP) != 0u)
	{
		float4 pbrSample = SAMPLE_SURFACE(pbrMap);
		roughness = clamp(pbrSample.r, 0.04f, 1.0f);
		metallic = saturate(pbrSample.g);
		cavity = (pbrSample.b > 0.01f) ? pbrSample.b : cavity;
		ao = (pbrSample.a > 0.01f) ? pbrSample.a : ao;
	}
	// 분리 데이터 맵은 t2 묶음보다 우선한다. 묶음의 "0.01 이하는 없음" 규칙은 적용하지 않고 값을 그대로 쓴다.
	[branch] if ((gMaterial.materialFlags & FLAG_HAS_ROUGHNESS_MAP) != 0u)
		roughness = clamp(SAMPLE_SURFACE(roughnessMap).r, 0.04f, 1.0f);
	[branch] if ((gMaterial.materialFlags & FLAG_HAS_METALLIC_MAP) != 0u)
		metallic = saturate(SAMPLE_SURFACE(metallicMap).r);
	[branch] if ((gMaterial.materialFlags & FLAG_HAS_AO_MAP) != 0u)
		ao = saturate(SAMPLE_SURFACE(aoMap).r);
	[branch] if ((gMaterial.materialFlags & FLAG_HAS_CAVITY_MAP) != 0u)
		cavity = saturate(SAMPLE_SURFACE(cavityMap).r);

	// 4. 발광 (Emission)
	float3 emission = gMaterial.emissiveColor;
	[branch]
	if ((gMaterial.materialFlags & FLAG_HAS_EMISSIVE_MAP) != 0u)
	{
		float4 emissionSample = SAMPLE_SURFACE(emissiveMap);
		emission = emissionSample.rgb * (any(gMaterial.emissiveColor > 0.0f) ? gMaterial.emissiveColor : 1.0f);
	}

	const bool isGrass = (input.GrassRoot.w > 0.0f);
	const bool isTreeFoliage = !isGrass && dot(input.GrassRoot.xyz, input.GrassRoot.xyz) > 0.5f;
	const bool isFoliageCard = isGrass || ((gMaterial.materialFlags >> MATERIAL_ALPHA_CUTOFF_SHIFT) != 0u);
	uint defaultMeshFlags = FLAG_RECEIVE_SHADOWS | (isFoliageCard ? 0u : FLAG_APPLY_SSAO) | (input.NoDecals > 0.5f ? 0u : FLAG_RECEIVE_DECALS);
	if (isGrass) defaultMeshFlags |= FLAG_FOLIAGE_TRANSMISSION;
	if (isGrass || isTreeFoliage) defaultMeshFlags |= FLAG_FOLIAGE_WIND;

	ApplyGrassClumpVariation(input.GrassRoot, input.GrassVariation, diffuse.rgb);
	if (isGrass && (gMaterial.materialFlags & (FLAG_HAS_DIFFUSE_MAP | FLAG_HAS_NORMAL_MAP)) == 0u)
	{
		ApplyGrassBladeMicroDetail(input.GrassRoot, input.TexCoord, input.CardHeight, input.Tangent,
			diffuse.rgb, worldNormal, roughness, cavity);
	}
	BlendGrassCardRoot(input.GrassRoot, input.CardHeight, diffuse.rgb, worldNormal, ao);
	uint shadingModel = GetMaterialShadingModel(gMaterial.materialFlags);
	float3 shadingParams = gMaterial.shadingParams;
	if (shadingModel != SHADING_MODEL_UNLIT)
	{
		if (input.GrassRoot.w < 0.0f)
			ApplySkinnedSurfaceWetness(diffuse.rgb, roughness, metallic,
				input.GrassRoot, input.TexCoord, input.Color.a);
		else
			ApplySurfaceWetness(diffuse.rgb, roughness, metallic, input.WorldPos, normalize(input.Normal));

		const float foliageHeight = isGrass ? input.CardHeight : 1.0f;
		ApplySurfaceAccumulation(input.WorldPos, worldNormal, diffuse.rgb, roughness, metallic,
			emission, shadingModel, shadingParams, 1.0f, 0.0f, isFoliageCard, foliageHeight);
	}
	output.Diffuse = diffuse;
	output.Normal = float4(worldNormal * 0.5f + 0.5f, PackShadingData(shadingModel, defaultMeshFlags));
	output.PBR = float4(ApplySpecularAntiAliasing(roughness, worldNormal), metallic, cavity, ao);
	output.Emission = float4(emission, 1.0f);
	output.Picking = input.PickingId;
	output.ShadingData = float4(shadingParams, gMaterial.specularLevel);
	// 이방성(G12): 결 방향은 메시 접선. 법선 기준 틀의 회전각으로 RT5 g에 둔다.
	if (shadingModel == SHADING_MODEL_ANISOTROPIC)
		output.ShadingData.g = EncodeAnisotropyAngle(worldNormal, input.Tangent);

	return output;
}

#undef SAMPLE_SURFACE
