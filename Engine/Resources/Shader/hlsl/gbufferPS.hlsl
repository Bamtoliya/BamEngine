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
	float4 Position : SV_TARGET4;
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
#ifdef BAM_GBUFFER_COAST_BLEND
	float  SandBlend; // offsets 64–80 in a 96-byte material buffer
	float  SandRoughness;
	float  RockHeightInfluence;
	float  MacroVariationStrength;
	float  DetailNormalStrength;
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
#if defined(BAM_GBUFFER_PARALLAX) || defined(BAM_GBUFFER_COAST_BLEND)
Texture2D heightMap : register(t4, space1); // R: Linear Height
SamplerState heightSampler : register(s4, space1);
#endif
#ifdef BAM_GBUFFER_COAST_BLEND
Texture2D sandColorMap : register(t5, space1);
Texture2D sandNormalMap : register(t6, space1);
SamplerState sandColorSampler : register(s5, space1);
SamplerState sandNormalSampler : register(s6, space1);
#endif

SamplerState materialSampler : register(s0, space1);
#ifdef BAM_GBUFFER_PARALLAX
#define SAMPLE_SURFACE(map) map.SampleGrad(materialSampler, surfaceUv, uvDx, uvDy)
#else
#define SAMPLE_SURFACE(map) map.Sample(materialSampler, input.TexCoord)
#endif

#ifdef BAM_GBUFFER_COAST_BLEND
float CoastalMacroCell(float2 cell)
{
	return frac(sin(dot(cell, float2(127.1f, 311.7f))) * 43758.5453f);
}

float CoastalRockMacro(float3 worldPosition)
{
	const float2 position = (worldPosition.xy + worldPosition.z * float2(0.39f, 0.73f)) * 0.32f;
	const float2 cell = floor(position);
	const float2 fraction = smoothstep(0.0f, 1.0f, frac(position));
	const float lower = lerp(CoastalMacroCell(cell), CoastalMacroCell(cell + float2(1.0f, 0.0f)), fraction.x);
	const float upper = lerp(CoastalMacroCell(cell + float2(0.0f, 1.0f)), CoastalMacroCell(cell + 1.0f), fraction.x);
	return lerp(lower, upper, fraction.y) * 2.0f - 1.0f;
}
#endif

PS_OUTPUT main(PS_INPUT input, bool isFrontFace : SV_IsFrontFace)
{
#if defined(BAM_GBUFFER_PARALLAX) || defined(BAM_GBUFFER_COAST_BLEND)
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
#ifdef BAM_GBUFFER_COAST_BLEND
	// The cutaway's vertex alpha paints sand coverage on an opaque surface.
	vertexColor.a = 1.0f;
#endif
	float4 diffuse = gMaterial.baseColor * vertexColor;
	[branch]
	if (gMaterial.materialFlags & FLAG_HAS_DIFFUSE_MAP)
	{
		diffuse *= SAMPLE_SURFACE(diffuseMap);
	}
	if (diffuse.a < GetAlphaDiscardThreshold(gMaterial.materialFlags))
		discard;

	// 2. 법선 계산 (Normal)
	float3 worldNormal = N;
	[branch]
	if (gMaterial.materialFlags & FLAG_HAS_NORMAL_MAP)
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
	if (gMaterial.materialFlags & FLAG_HAS_PBR_MAP)
	{
		float4 pbrSample = SAMPLE_SURFACE(pbrMap);
		roughness = clamp(pbrSample.r, 0.04f, 1.0f);
		metallic = saturate(pbrSample.g);
		cavity = (pbrSample.b > 0.01f) ? pbrSample.b : cavity;
		ao = (pbrSample.a > 0.01f) ? pbrSample.a : ao;
	}
	// 분리 데이터 맵은 t2 묶음보다 우선한다. 묶음의 "0.01 이하는 없음" 규칙은 적용하지 않고 값을 그대로 쓴다.
	[branch] if (gMaterial.materialFlags & FLAG_HAS_ROUGHNESS_MAP)
		roughness = clamp(SAMPLE_SURFACE(roughnessMap).r, 0.04f, 1.0f);
	[branch] if (gMaterial.materialFlags & FLAG_HAS_METALLIC_MAP)
		metallic = saturate(SAMPLE_SURFACE(metallicMap).r);
	[branch] if (gMaterial.materialFlags & FLAG_HAS_AO_MAP)
		ao = saturate(SAMPLE_SURFACE(aoMap).r);
	[branch] if (gMaterial.materialFlags & FLAG_HAS_CAVITY_MAP)
		cavity = saturate(SAMPLE_SURFACE(cavityMap).r);

#ifdef BAM_GBUFFER_COAST_BLEND
	const float coverage = saturate(input.Color.a);
	float sandWeight = 0.0f;
	[branch] if (coverage > 0.0f && gMaterial.SandBlend > 0.0f && (gMaterial.materialFlags & FLAG_HAS_SAND_COLOR) != 0u)
	{
		// Bias fractional coverage toward low rock texels without moving the painted endpoints.
		float coverageWithHeight = coverage;
		if ((gMaterial.materialFlags & FLAG_HAS_PARALLAX_HEIGHT) != 0u && coverage < 1.0f && gMaterial.RockHeightInfluence > 0.0f)
		{
			const float rockHeight = heightMap.SampleGrad(heightSampler, input.TexCoord, uvDx, uvDy).r;
			coverageWithHeight += (0.5f - rockHeight) * (4.0f * coverage * (1.0f - coverage)) * saturate(gMaterial.RockHeightInfluence);
		}
		sandWeight = saturate(gMaterial.SandBlend) * smoothstep(0.08f, 0.92f, coverageWithHeight);
		[branch] if (sandWeight > 0.0f)
		{
			const float3 sandColor = sandColorMap.SampleGrad(sandColorSampler, input.TexCoord, uvDx, uvDy).rgb;
			float3 sandNormal = N;
			const float3 orthoTangent = input.Tangent - dot(input.Tangent, N) * N;
			if ((gMaterial.materialFlags & FLAG_HAS_SAND_NORMAL) != 0u && dot(orthoTangent, orthoTangent) > 1e-6f)
			{
				const float3 T = normalize(orthoTangent);
				const float3 sampleValue = sandNormalMap.SampleGrad(sandNormalSampler, input.TexCoord, uvDx, uvDy).xyz;
				float3 tangentNormal;
				if (TryDecodeTangentNormal(sampleValue, (gMaterial.materialFlags & FLAG_SAND_NORMAL_BC5) != 0u, tangentNormal))
					sandNormal = normalize(mul(tangentNormal, float3x3(T, cross(N, T), N)));
			}
			diffuse.rgb = lerp(diffuse.rgb, sandColor, sandWeight);
			worldNormal = normalize(lerp(worldNormal, sandNormal, sandWeight));
			roughness = lerp(roughness, clamp(gMaterial.SandRoughness, 0.04f, 1.0f), sandWeight);
			metallic = lerp(metallic, 0.0f, sandWeight);
			cavity = lerp(cavity, 1.0f, sandWeight);
			ao = lerp(ao, 1.0f, sandWeight);
		}
	}

	const float macroStrength = saturate(gMaterial.MacroVariationStrength) * (1.0f - sandWeight);
	[branch] if (macroStrength > 0.0f)
	{
		const float noise = CoastalRockMacro(input.WorldPos);
		const float variation = noise * (1.7f - 0.7f * abs(noise)) * macroStrength;
		diffuse.rgb *= 1.0f + float3(0.48f, 0.27f, 0.04f) * variation;
		roughness = clamp(roughness - 0.24f * variation, 0.04f, 1.0f);
	}

	[branch] if (gMaterial.DetailNormalStrength > 0.0f && (gMaterial.materialFlags & FLAG_HAS_SAND_NORMAL) != 0u)
	{
		const float3 orthoTangent = input.Tangent - dot(input.Tangent, N) * N;
		if (dot(orthoTangent, orthoTangent) > 1e-6f)
		{
			const float3 T = normalize(orthoTangent);
			const float3 B = cross(N, T);
			// shortcut: sand grain supplies both micro normals, use a separate map when rock needs a distinct grain.
			const float detailTiling = 5.3f;
			const float3 sampleValue = sandNormalMap.SampleGrad(sandNormalSampler, input.TexCoord * detailTiling,
				uvDx * detailTiling, uvDy * detailTiling).xyz;
			float3 tangentDetail;
			if (TryDecodeTangentNormal(sampleValue, (gMaterial.materialFlags & FLAG_SAND_NORMAL_BC5) != 0u, tangentDetail))
			{
				const float3 up = float3(0.0f, 0.0f, 1.0f);
				const float strength = saturate(gMaterial.DetailNormalStrength) * lerp(0.65f, 1.0f, sandWeight);
				const float3 detail = normalize(lerp(up, tangentDetail, strength));
				const float3 t = float3(dot(worldNormal, T), dot(worldNormal, B), dot(worldNormal, N)) + up;
				const float3 u = detail * float3(-1.0f, -1.0f, 1.0f);
				const float3 combined = t * dot(t, u) - u * t.z;
				worldNormal = normalize(mul(combined, float3x3(T, B, N)));
			}
		}
	}
#endif

	// 4. 발광 (Emission)
	float3 emission = gMaterial.emissiveColor;
	[branch]
	if (gMaterial.materialFlags & FLAG_HAS_EMISSIVE_MAP)
	{
		float4 emissionSample = SAMPLE_SURFACE(emissiveMap);
		emission = emissionSample.rgb;
	}

	uint defaultMeshFlags = FLAG_RECEIVE_SHADOWS | FLAG_APPLY_SSAO | (input.NoDecals > 0.5f ? 0u : FLAG_RECEIVE_DECALS);
	if (input.GrassRoot.w > 0.0f) defaultMeshFlags |= FLAG_FOLIAGE_TRANSMISSION;

	ApplyGrassClumpVariation(input.GrassRoot, input.GrassVariation, diffuse.rgb);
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

		const bool isGrassFoliage = (input.GrassRoot.w > 0.0f);
		ApplySurfaceAccumulation(input.WorldPos, worldNormal, diffuse.rgb, roughness, metallic,
			emission, shadingModel, shadingParams, 1.0f, 0.0f, isGrassFoliage, input.CardHeight);
	}
	output.Diffuse = diffuse;
	output.Normal = float4(worldNormal * 0.5f + 0.5f, PackShadingData(shadingModel, defaultMeshFlags));
	output.PBR = float4(ApplySpecularAntiAliasing(roughness, worldNormal), metallic, cavity, ao);
	output.Emission = float4(emission, 1.0f);
	output.Position = float4(input.WorldPos, input.PickingId);
	output.ShadingData = float4(shadingParams, gMaterial.specularLevel);
	// 이방성(G12): 결 방향은 메시 접선. 법선 기준 틀의 회전각으로 RT5 g에 둔다.
	if (shadingModel == SHADING_MODEL_ANISOTROPIC)
		output.ShadingData.g = EncodeAnisotropyAngle(worldNormal, input.Tangent);

	return output;
}

#undef SAMPLE_SURFACE
