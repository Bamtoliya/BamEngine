#include "common.hlsli"
#include "light.hlsli"
#include "shading_flags.hlsli"
#include "fog.hlsli"
#include "cloud.hlsli"
#include "probeGISample.hlsli"
#include "aerialPerspective.hlsli"
#include "anisotropy.hlsli"
#include "bindlessSpace4.hlsli"
#include "worldPosition.hlsli"
#include "surfaceWetness.hlsli"

struct PS_INPUT
{
	float4 Position : SV_POSITION;
	float2 TexCoord : TEXCOORD0;
};

struct ShadowData
{
	float4x4 LightViewProjections[3];
	float4 CascadeSplits;
	float BaseBias;
	float SlopeBias;
	float NormalBias;
	float _pad;
	float4x4 SpotViewProjection;
	float SpotBaseBias;
	float SpotSlopeBias;
	float SpotNormalBias;
	float HasSpotShadow;
	float PointBaseBias;
	float PointSlopeBias;
	float PointNormalBias;
	float HasPointShadow;
	float3 PointLightPos;
	float PointLightRange;
};

TextureCube gIrradianceMap : register(t10, space3);
TextureCube gPrefilteredEnvMap : register(t11, space3);
Texture2D gBRDFLut : register(t12, space3);

struct LightingPassData
{
    ShadowData Shadow;
    VolumetricCloudData Cloud;
    uint CloudShadowLight;
    uint UseSubsurfaceScattering; // 1이면 Subsurface 픽셀의 확산광을 SV_TARGET1(_SssDiffuse)로 분리한다(화면 공간 산란 패스가 합성)
    uint DebugModeAndFrameSlot;
    float PlanetRadius;
    uint HasIBLMaps;
    float IBLIntensity;
    uint UseTiledCulling;
    float ShadowAmbientFloor;
    float3 SkyZenithColor;
    float SkyIntensity;
    uint4 RaytracedShadowLights; // 마스크(t14)의 채널별 광원 버퍼 인덱스. 빈 채널은 INVALID_LIGHT_INDEX
    // 섀도맵을 가진 광원의 버퍼 인덱스. 다른 광원은 섀도맵을 읽지 않는다.
    uint CascadeShadowLight;
    uint SpotShadowLight;
    uint PointShadowLight;
    uint UseRaytracedReflections; // 1이면 t15의 반사를 환경광 반사 대신 합성한다
    uint UseAmbientOcclusion;     // 1이면 t13의 앰비언트 오클루전(r)을 환경광에 곱한다
    uint UseTranslucentShadow;    // 1이면 t5(space1)의 투과율 섀도맵을 섀도맵 필터에 곱한다
    float CloudShadowStrength;
    float CloudShadowScale;
    ProbeGILightingData ProbeGI;  // Enabled가 1이면 space1 t2·t3의 아틀라스로 볼륨 안의 확산 환경광을 바꾼다
    AerialPerspectiveData Aerial;
    // Q6-C ReSTIR DI/GI 출력(space4 Bindless, 0xFFFFFFFF이면 비활성)
    uint ReSTIRIndirectTex;
    uint ReSTIRDirectTex;
    float ReSTIRGIBlend;
    uint ReSTIRDIBlendAndDebug; // [15:0]=DI 블렌드(0..1000), [19:16]=DebugView(0=Off,1=GI,2=DI,3=Composite)
    // Q6-B Virtual Shadow Maps 출력(space4 Bindless, 0xFFFFFFFF이면 비활성)
    uint VSMShadowMaskTex;
    uint VSMFlagsAndDebug; // bit 0=Active, [19:16]=DebugView(0=Off,1=DirMask,2=ClipmapHeatmap,3=Combined)
    // Q6-A Meshlet / VisibilityBuffer 디버그·리졸브 출력(space4 Bindless, 0xFFFFFFFF이면 비활성)
    uint VisBufOverlayTex;
    uint VisBufFlagsAndDebug; // bit 0=Active, [19:16]=DebugView(0=Off,1=MeshletID,2=TriangleID,3=InstanceID,4=ResolvedLit)
    // Feature (3): 해안선·폭포 바위 수막(U2-4.4..U2-4.6, space4 Bindless ShoreSDF 공유)
    float4 ShoreSdfDomain;
    uint ShoreSdfTex;
    float WetnessFilmStrength;
    float WetnessStreakSpeed;
    float WetnessPad;
};

Texture2D gDiffuse : register(t0, space3);
Texture2D gNormal : register(t1, space3);
Texture2D gPBR : register(t2, space3);
Texture2D gEmission : register(t3, space3);
Texture2D<float> gDepth : register(t4, space3);
Texture2D gShadowDepth : register(t5, space3);
// G-Buffer RT5 _ShadingData: a = Specular Level(비금속 F0 = 0.08 × 값), rgb = 셰이딩 모델별 값
Texture2D gShadingData : register(t17, space3);
TextureCube gPointShadowDepth : register(t7, space3);
StructuredBuffer<uint2> gTileLightGrid : register(t8, space3);
StructuredBuffer<uint>  gTileLightIndexList : register(t9, space3);
// 광원별 레이트레이싱 그림자 가시성(1 = 빛, 0 = 차폐). TLAS에 들어간 정적 불투명 캐스터만 반영한다.
Texture2D<float4> gRaytracedShadowMask : register(t14, space3);
// 합성 비율을 곱한 반사(rgb)와 합성 비율(a). 비율이 0이면 기존 환경광 반사를 쓴다.
Texture2D<float4> gRaytracedReflection : register(t15, space3);
// 화면 공간·레이트레이싱 앰비언트 오클루전의 누적 결과(r = 가시성). Compute에서는 같은 번호에 TLAS를 묶는다.
Texture2D<float4> gAmbientOcclusion : register(t13, space3);

SamplerState gBufferSampler : register(s0, space3);
ConstantBuffer<LightingPassData> gLightingData : register(b1, space3);
Texture3D<float4> gCloudBaseShape : register(t0, space1);
Texture2D<float4> gCloudWeatherMap : register(t1, space1);
SamplerState gCloudSampler : register(s0, space1);
// 프로브 GI 조도·거리 아틀라스(probeGIBlend*RTCS가 씀). gBufferSampler(선형)로 읽는다.
Texture2D<float4> gProbeIrradianceAtlas : register(t2, space1);
Texture2D<float4> gProbeDistanceAtlas : register(t3, space1);
// 프로브 상태(rgb 벽 속에서 옮긴 거리, a 사용 여부). probeGIRelocateRTCS가 쓴다.
Texture2D<float4> gProbeData : register(t4, space1);
// 반투명 캐스터의 투과율 섀도맵(방향·스포트 아틀라스와 같은 배치). rgb = 광원 쪽에서 쌓은 투과율, a = 가장 앞 반투명 표면의 광원 깊이(없으면 1).
Texture2D<float4> gShadowTransmittance : register(t5, space1);
// Diagnostic 34 only: independent material table SRV to the CSM atlas (normally unbound).
Texture2D<float> gDiagnosticShadowAtlas : register(t6, space1);

static const float PI = 3.14159265359f;
static const uint INVALID_LIGHT_INDEX = 0xFFFFFFFFu;

float DistributionGGX(float3 normal, float3 halfVector, float roughness)
{
	float a2 = roughness * roughness * roughness * roughness;
	float normalDotHalf = max(dot(normal, halfVector), 0.0f);
	float denominator = normalDotHalf * normalDotHalf * (a2 - 1.0f) + 1.0f;

	return a2 / (PI * denominator * denominator);
}

float GeometrySmith(float normalDotView, float normalDotLight, float roughness)
{
	float k = (roughness + 1.0f) * (roughness + 1.0f) / 8.0f;
	float geometryView = normalDotView / (normalDotView * (1.0f - k) + k);
	float geometryLight = normalDotLight / (normalDotLight * (1.0f - k) + k);

	return geometryView * geometryLight;
}

float3 FresnelSchlick(float cosTheta, float3 f0)
{
	return f0 + (1.0f - f0) * pow(saturate(1.0f - cosTheta), 5.0f);
}

float3 EnvBRDFApprox(float3 f0, float roughness, float normalDotView)
{
	const float4 c0 = float4(-1.0f, -0.0275f, -0.572f, 0.022f);
	const float4 c1 = float4(1.0f, 0.0425f, 1.04f, -0.04f);
	float4 r = roughness * c0 + c1;
	float a004 = min(r.x * r.x, exp2(-9.28f * normalDotView)) * r.x + r.y;
	float2 AB = float2(-1.04f, 1.04f) * a004 + r.zw;
	return f0 * AB.x + AB.y;
}

// Lagarde (2014) Specular Occlusion: 거칠기·시선각에 따라 정반사 AO 감쇠를 조절해 구석 반사 암전을 완화한다.
float ComputeSpecularOcclusion(float normalDotView, float ao, float roughness)
{
	return saturate(pow(max(normalDotView + ao, 1e-4f), exp2(-16.0f * roughness - 1.0f)) - 1.0f + ao);
}

static const float2 VOGEL_DISK_16[16] = {
	float2(-0.1345f, 0.1165f), float2(0.1874f, -0.2443f), float2(-0.0694f, 0.3891f), float2(-0.2505f, -0.3951f),
	float2(0.5057f, 0.1706f),  float2(-0.4907f, 0.2928f), float2(0.2072f, -0.6033f), float2(0.2520f, 0.6375f),
	float2(-0.6277f, -0.3292f), float2(0.6791f, -0.2741f), float2(-0.3541f, 0.7247f), float2(-0.2198f, -0.8197f),
	float2(0.7161f, 0.4921f),  float2(-0.8407f, 0.3168f), float2(0.4746f, -0.7937f), float2(0.1895f, 0.9657f)
};

bool FindBlocker(float3 projCoord, float depthBias, float2 searchRadius, float2x2 rot, float2 minUV, float2 maxUV, uint2 shadowDims, out float avgBlockerDepth)
{
	int blockerCount = 0;
	float blockerDepthSum = 0.0f;

	// 중심 텍셀 + 8개 샘플로 주변 차폐물(Blocker) 평균 깊이 탐색 (얇은 나뭇가지·잎 누락 방지, Load 사용)
	{
		float2 centerUV = clamp(projCoord.xy, minUV, maxUV);
		int2 centerTexel = int2(min(uint2(centerUV * float2(shadowDims)), shadowDims - 1u));
		float centerDepth = gShadowDepth.Load(int3(centerTexel, 0)).r;
		if (centerDepth < projCoord.z - depthBias)
		{
			blockerDepthSum += centerDepth;
			blockerCount++;
		}
	}
	for (int i = 0; i < 8; ++i)
	{
		float2 offset = mul(rot, VOGEL_DISK_16[i * 2]) * searchRadius;
		float2 sampleUV = clamp(projCoord.xy + offset, minUV, maxUV);
		int2 texelCoord = int2(min(uint2(sampleUV * float2(shadowDims)), shadowDims - 1u));
		float sampleDepth = gShadowDepth.Load(int3(texelCoord, 0)).r;
		if (sampleDepth < projCoord.z - depthBias)
		{
			blockerDepthSum += sampleDepth;
			blockerCount++;
		}
	}

	if (blockerCount == 0)
	{
		avgBlockerDepth = 0.0f;
		return false;
	}

	avgBlockerDepth = blockerDepthSum / float(blockerCount);
	return true;
}

// 깊이 텍스처를 선형 보간하지 않고 2x2 GatherRed 비교 후 가시성만 보간하는 PCF 필터
float SampleShadowPCF2x2(float2 uv, float receiverDepth, float depthBias, uint2 shadowDims)
{
	const float4 d = gShadowDepth.GatherRed(gBufferSampler, uv);
	const float threshold = receiverDepth - depthBias;
	const float4 cmp = float4(
		threshold <= d.x ? 1.0f : 0.0f,
		threshold <= d.y ? 1.0f : 0.0f,
		threshold <= d.z ? 1.0f : 0.0f,
		threshold <= d.w ? 1.0f : 0.0f);
	const float2 f = frac(uv * float2(shadowDims) - 0.5f);
	return lerp(lerp(cmp.w, cmp.z, f.x), lerp(cmp.x, cmp.y, f.x), f.y);
}

// 받는 면보다 광원 쪽에 있는 반투명 표면의 투과율을 필터 반지름 안에서 평균한다. 투과율 맵은 노이즈 없이 매끈해 8탭이면 충분하다.
// 깊이(a)가 받는 면보다 뒤인 표면은 이 면을 가리지 않으므로 무시한다.
float SampleTranslucentTransmittance(float2 atlasUV, float receiverDepth, float depthBias, float2 minUV, float2 maxUV, float2x2 rot, float2 texelSize, float filterRadius)
{
	if (gLightingData.UseTranslucentShadow == 0u)
		return 1.0f;
	uint width, height;
	gShadowTransmittance.GetDimensions(width, height);
	float transmittance = 0.0f;
	[unroll]
	for (int i = 0; i < 8; ++i)
	{
		float2 sampleUV = clamp(atlasUV + mul(rot, VOGEL_DISK_16[i * 2]) * filterRadius, minUV, maxUV);
		// 깊이를 보간하면 경계에서 잘못 판정하므로 텍셀을 그대로 읽는다.
		float4 texel = gShadowTransmittance.Load(int3(min(uint2(sampleUV * float2(width, height)), uint2(width - 1u, height - 1u)), 0));
		transmittance += (texel.a < receiverDepth - depthBias) ? texel.r : 1.0f;
	}
	return transmittance / 8.0f;
}

// ── 캐스케이드 디버그 시각화 매크로 (1로 설정 시 영역별 RGB 틴트 출력) ──
#define DEBUG_CASCADE_COLORS 0

// ── 타일 조명 디버그 시각화 매크로 (1로 설정 시 타일 격자 및 광원 수 히트맵 출력) ──
#define DEBUG_TILE_LIGHT_HEATMAP 0

float3 GetTileHeatmapColor(uint count)
{
    if (count == 0u)
        return float3(0.02f, 0.02f, 0.05f);
    if (count <= 3u)
        return lerp(float3(0.0f, 0.2f, 0.8f), float3(0.0f, 0.8f, 0.4f), count / 3.0f);
    if (count <= 8u)
        return lerp(float3(0.0f, 0.8f, 0.4f), float3(0.9f, 0.9f, 0.0f), (count - 3.0f) / 5.0f);
    if (count <= 20u)
        return lerp(float3(0.9f, 0.9f, 0.0f), float3(1.0f, 0.2f, 0.0f), (count - 8.0f) / 12.0f);
    if (count <= 256u)
        return float3(1.0f, 0.0f, 0.5f); // 20~256: 핫핑크
    return float3(1.0f, 0.0f, 0.0f); // 256 초과 (오버플로 타일): 경고용 순수 레드
}

float3 ApplyTileHeatmapDebug(float3 baseColor, uint count, float2 screenPos)
{
	uint2 p = uint2(screenPos) % 16u;
	if (p.x == 0u || p.y == 0u)
		return float3(0.9f, 0.9f, 0.9f);

	float3 heatmap = GetTileHeatmapColor(count);
	return lerp(baseColor, heatmap, 0.6f);
}

// 섀도맵 PCSS의 필터 반지름 범위(텍셀). 광원 크기가 0이어도 계단 현상을 줄이려고 최소 반지름으로 거른다.
static const float SHADOW_MIN_FILTER_TEXELS = 1.5f;
// 이보다 넓은 반그림자는 이 폭으로 자른다. 가리는 물체 탐색 범위도 같다.
static const float SHADOW_MAX_FILTER_TEXELS = 16.0f;
// 점·스포트 섀도맵의 Near (LightSystem.cpp와 같다)
static const float LOCAL_SHADOW_NEAR = 0.05f;

// perspectiveLH_ZO 깊이를 광원에서의 거리(뷰 z)로 되돌린다.
float LinearizeShadowDepth(float depth, float nearZ, float farZ)
{
	return nearZ / max(1.0f - depth * (farZ - nearZ) / farZ, 1e-5f);
}

// 반그림자 반지름 식은 raytracedShadow.hlsli·LightSourceSize.h의 GetPenumbraRadius와 같다.
float ShadowPenumbraRadius(bool directional, float sourceSize, float blockerDistance, float lightDistance)
{
	if (sourceSize <= 0.0f || blockerDistance <= 0.0f)
		return 0.0f;
	if (directional)
		return blockerDistance * sourceSize;
	return sourceSize * blockerDistance / max(lightDistance - blockerDistance, 1e-3f);
}

// 단일 캐스케이드에 대한 PCSS + Vogel Disk 16-Tap 샘플링(식생은 무노이즈 연속 4x4 텐트 PCF). sourceSize는 광원 겉보기 반각의 탄젠트다.
float EvaluateCascadeShadow(uint cascadeIndex, float3 worldPos, float3 normal, float3 lightDirection, float depthBias, float2 screenPos, float2x2 rot, uint2 shadowDims, float2 texelSize, float sourceSize, bool isFoliage = false)
{
	const float4x4 lightViewProjection = gLightingData.Shadow.LightViewProjections[cascadeIndex];
	// 캐스케이드별 월드 텍셀 크기에 비례한 NormalBias 적용.
	// 구형 수관 법선(UseSphericalCanopyNormals) 뒷면에서도 법선이 옆으로 누워 깊이 여유가 사라지지 않도록 광원축 깊이 오프셋을 함께 더한다.
	const float uvPerMeter = 0.25f * length(lightViewProjection[0].xyz);
	const float worldTexel = 1.0f / max(uvPerMeter * float(shadowDims.x), 1e-4f);
	const float cascadeNormalBias = isFoliage
		? max(gLightingData.Shadow.NormalBias * 1.5f, worldTexel * 1.15f)
		: max(gLightingData.Shadow.NormalBias, worldTexel * 0.75f);
	const float3 lightAxisOffset = isFoliage ? (lightDirection * (worldTexel * 0.85f)) : float3(0.0f, 0.0f, 0.0f);
	const float3 biasedWorldPos = worldPos + normal * cascadeNormalBias + lightAxisOffset;

	float4 lightClip = mul(lightViewProjection, float4(biasedWorldPos, 1.0f));
	float3 projection = lightClip.xyz / max(lightClip.w, 0.0001f);
	projection.xy = projection.xy * 0.5f + 0.5f;
	projection.y = 1.0f - projection.y;

	if (projection.x < 0.0f || projection.x > 1.0f || projection.y < 0.0f || projection.y > 1.0f || projection.z > 1.0f)
	{
		return 1.0f;
	}

	float2 atlasOffset = float2((cascadeIndex % 2) * 0.5f, (cascadeIndex / 2) * 0.5f);
	float2 atlasUV = projection.xy * 0.5f + atlasOffset;
	float3 atlasProj = float3(atlasUV, projection.z);

	float2 minUV = atlasOffset + texelSize * 1.5f;
	float2 maxUV = atlasOffset + 0.5f - texelSize * 1.5f;
	// Diagnostic: keep the matrix, cascade choice and bias; bypass PCSS/Gather/PCF/transmittance.
	if ((gLightingData.DebugModeAndFrameSlot & 0xffu) == 21u)
	{
		const float2 uv = clamp(atlasUV, minUV, maxUV);
		const int2 texel = int2(min(uint2(uv * float2(shadowDims)), shadowDims - 1u));
		return projection.z - depthBias <= gShadowDepth.Load(int3(texel, 0)).r ? 1.0f : 0.0f;
	}

	// 얇은 식생 잎은 희소 PCSS 블로커 탐색과 화면 IGN 회전 노이즈가 SSSS(sssBlurPS)에서 얼룩 점멸로 증폭되므로,
	// 빈틈 없는 연속 4x4 PCF2x2 텐트 커널(반경 ±2.5텍셀, 16탭 동일 비용, 회전 노이즈 0)로 안정화한다.
	float filterRadiusScale = texelSize.x * (isFoliage ? 2.5f : SHADOW_MIN_FILTER_TEXELS);
	const float translucent = SampleTranslucentTransmittance(atlasUV, projection.z, depthBias, minUV, maxUV, rot, texelSize, filterRadiusScale);
	if (isFoliage)
	{
		static const float kTentOffsets[4] = { -1.5f, -0.5f, 0.5f, 1.5f };
		static const float kTentWeights[4] = { 1.0f, 3.0f, 3.0f, 1.0f };
		float foliageVis = 0.0f;
		[unroll]
		for (int ty = 0; ty < 4; ++ty)
		{
			[unroll]
			for (int tx = 0; tx < 4; ++tx)
			{
				const float2 offsetUV = float2(kTentOffsets[tx], kTentOffsets[ty]) * texelSize;
				const float2 sampleUV = clamp(atlasProj.xy + offsetUV, minUV, maxUV);
				foliageVis += SampleShadowPCF2x2(sampleUV, projection.z, depthBias, shadowDims) * (kTentWeights[tx] * kTentWeights[ty]);
			}
		}
		return (foliageVis / 64.0f) * translucent;
	}

	if (sourceSize > 0.0f)
	{
		float avgBlockerDepth = 0.0f;
		if (!FindBlocker(atlasProj, depthBias, texelSize * SHADOW_MAX_FILTER_TEXELS, rot, minUV, maxUV, shadowDims, avgBlockerDepth))
		{
			// 얇은 알파 컷아웃 잎이 9개 희소 점 샘플 사이로 빠진 경우 중심 2x2 PCF를 확인해 급격한 양지(1.0) 점멸을 막는다.
			if (SampleShadowPCF2x2(atlasProj.xy, projection.z, depthBias, shadowDims) >= 0.999f)
				return translucent;
		}
		else
		{
			// 직교 투영이라 월드 1m당 깊이와 아틀라스 UV 변화가 위치와 무관하다(아틀라스는 캐스케이드마다 절반 크기).
			const float depthPerMeter = max(length(lightViewProjection[2].xyz), 1e-6f);
			const float blockerDistance = max(projection.z - avgBlockerDepth, 0.0f) / depthPerMeter;
			filterRadiusScale = clamp(ShadowPenumbraRadius(true, sourceSize, blockerDistance, 0.0f) * uvPerMeter,
				texelSize.x * SHADOW_MIN_FILTER_TEXELS, texelSize.x * SHADOW_MAX_FILTER_TEXELS);
		}
	}
	float2 filterRadius = float2(filterRadiusScale, filterRadiusScale);

	float visibility = 0.0f;
	for (int i = 0; i < 16; ++i)
	{
		float2 sampleOffset = mul(rot, VOGEL_DISK_16[i]) * filterRadius;
		float2 sampleUV = clamp(atlasProj.xy + sampleOffset, minUV, maxUV);
		visibility += SampleShadowPCF2x2(sampleUV, projection.z, depthBias, shadowDims);
	}

	return visibility / 16.0f * translucent;
}

float3 GetCascadeDebugColor(float3 worldPosition)
{
	float viewDepth = mul(commonData.View, float4(worldPosition, 1.0f)).z;
	if (viewDepth > gLightingData.Shadow.CascadeSplits.z)
		return float3(1.0f, 1.0f, 1.0f);

	const float3 colors[3] = {
		float3(1.0f, 0.3f, 0.3f), // Cascade 0: 빨강
		float3(0.3f, 1.0f, 0.3f), // Cascade 1: 초록
		float3(0.3f, 0.5f, 1.0f)  // Cascade 2: 파랑
	};

	const float blendBandRatio = 0.15f;
	uint primaryCascade = 0;
	float splitDist = gLightingData.Shadow.CascadeSplits.x;

	if (viewDepth > gLightingData.Shadow.CascadeSplits.y)
	{
		primaryCascade = 2;
		splitDist = gLightingData.Shadow.CascadeSplits.z;
	}
	else if (viewDepth > gLightingData.Shadow.CascadeSplits.x)
	{
		primaryCascade = 1;
		splitDist = gLightingData.Shadow.CascadeSplits.y;
	}

	float3 color = colors[primaryCascade];
	float blendStart = splitDist * (1.0f - blendBandRatio);

	if (primaryCascade < 2 && viewDepth > blendStart)
	{
		float blendFactor = saturate((viewDepth - blendStart) / (splitDist - blendStart));
		color = lerp(color, colors[primaryCascade + 1], blendFactor);
	}
	return color;
}

float CalcShadowFactor(Light light, float3 worldPosition, float3 normal, float2 screenPos, bool isFoliage = false)
{
	if (!HasLightFlag(light.PackedFlags, LIGHT_FLAG_CAST_SHADOWS) ||
		GetLightType(light.PackedFlags) != LIGHT_TYPE_DIRECTIONAL)
	{
		return 1.0f;
	}

	float3 lightDirection = normalize(-light.Direction);
	float cosTheta = saturate(dot(normal, lightDirection));
	float sinTheta = sqrt(max(1.0f - cosTheta * cosTheta, 0.0f));
	float depthBias = gLightingData.Shadow.BaseBias + gLightingData.Shadow.SlopeBias * sinTheta;

	// 카메라 뷰 공간 깊이(View Z)를 기준으로 캐스케이드 선택
	float viewDepth = mul(commonData.View, float4(worldPosition, 1.0f)).z;
	if (viewDepth > gLightingData.Shadow.CascadeSplits.z)
	{
		return 1.0f; // 최대 그림자 거리 초과 시 그림자 생략
	}

	uint shadowWidth;
	uint shadowHeight;
	gShadowDepth.GetDimensions(shadowWidth, shadowHeight);
	uint2 shadowDims = uint2(shadowWidth, shadowHeight);
	float2 texelSize = 1.0f / float2(shadowDims);

	float randomAngle = InterleavedGradientNoise(screenPos) * 6.2831853f;
	float sinA, cosA;
	sincos(randomAngle, sinA, cosA);
	float2x2 rot = float2x2(cosA, -sinA, sinA, cosA);

	// 주 캐스케이드 및 전환 경계선 계산
	const float blendBandRatio = 0.15f; // 경계선 직전 15% 구간에서 블렌딩
	uint primaryCascade = 0;
	float splitDist = gLightingData.Shadow.CascadeSplits.x;

	if (viewDepth > gLightingData.Shadow.CascadeSplits.y)
	{
		primaryCascade = 2;
		splitDist = gLightingData.Shadow.CascadeSplits.z;
	}
	else if (viewDepth > gLightingData.Shadow.CascadeSplits.x)
	{
		primaryCascade = 1;
		splitDist = gLightingData.Shadow.CascadeSplits.y;
	}

	float blendStart = splitDist * (1.0f - blendBandRatio);
	const float sourceSize = max(light.SourceSize, 0.0f);
	float shadow = EvaluateCascadeShadow(primaryCascade, worldPosition, normal, lightDirection, depthBias, screenPos, rot, shadowDims, texelSize, sourceSize, isFoliage);

	// 1) 다음 캐스케이드와의 경계선 블렌딩 (Cascade 0 -> 1, Cascade 1 -> 2)
	if (primaryCascade < 2 && viewDepth > blendStart)
	{
		float blendFactor = saturate((viewDepth - blendStart) / (splitDist - blendStart));
		float nextShadow = EvaluateCascadeShadow(primaryCascade + 1, worldPosition, normal, lightDirection, depthBias, screenPos, rot, shadowDims, texelSize, sourceSize, isFoliage);
		shadow = lerp(shadow, nextShadow, blendFactor);
	}
	// 2) 마지막 캐스케이드(원거리)에서의 최대 거리 페이드아웃 (Fade-out to Light)
	else if (primaryCascade == 2 && viewDepth > blendStart)
	{
		float fadeFactor = saturate((splitDist - viewDepth) / (splitDist - blendStart));
		shadow = lerp(1.0f, shadow, fadeFactor);
	}

	return shadow;
}

float CalcSpotShadowFactor(Light light, float3 worldPosition, float3 normal, float2 screenPos)
{
	if (!HasLightFlag(light.PackedFlags, LIGHT_FLAG_CAST_SHADOWS) ||
		GetLightType(light.PackedFlags) != LIGHT_TYPE_SPOT ||
		gLightingData.Shadow.HasSpotShadow < 0.5f)
	{
		return 1.0f;
	}

	float3 toLight = light.Position - worldPosition;
	float distToLight = length(toLight);
	if (distToLight > light.Range || distToLight <= 0.001f)
	{
		return 1.0f;
	}

	float3 lightDirection = toLight / distToLight;
	float cosTheta = saturate(dot(normal, lightDirection));
	float sinTheta = sqrt(max(1.0f - cosTheta * cosTheta, 0.0f));
	float depthBias = gLightingData.Shadow.SpotBaseBias + gLightingData.Shadow.SpotSlopeBias * sinTheta;
	float3 biasedWorldPosition = worldPosition + normal * gLightingData.Shadow.SpotNormalBias;

	// 스팟 라이트 원근 클립 공간 변환
	float4 lightClip = mul(gLightingData.Shadow.SpotViewProjection, float4(biasedWorldPosition, 1.0f));
	if (lightClip.w <= 0.001f)
	{
		return 1.0f; // 광원 뒤쪽
	}

	float3 projection = lightClip.xyz / lightClip.w;
	projection.xy = projection.xy * 0.5f + 0.5f;
	projection.y = 1.0f - projection.y;

	// 원근 투영 절두체(Frustum) 경계 검사
	if (projection.x < 0.0f || projection.x > 1.0f || projection.y < 0.0f || projection.y > 1.0f || projection.z < 0.0f || projection.z > 1.0f)
	{
		return 1.0f;
	}

	uint shadowWidth, shadowHeight;
	gShadowDepth.GetDimensions(shadowWidth, shadowHeight);
	uint2 shadowDims = uint2(shadowWidth, shadowHeight);
	float2 texelSize = 1.0f / float2(shadowDims);

	// 우하단 사분면 (0.5, 0.5) 아틀라스 매핑
	float2 atlasOffset = float2(0.5f, 0.5f);
	float2 atlasUV = projection.xy * 0.5f + atlasOffset;
	float3 atlasProj = float3(atlasUV, projection.z);

	// 아틀라스 우하단 사분면 경계 클램핑 (사분면 침범 방지)
	float2 minUV = atlasOffset + texelSize * 1.5f;
	float2 maxUV = float2(1.0f, 1.0f) - texelSize * 1.5f;

	// 픽셀별 무작위 회전각 계산
	float randomAngle = InterleavedGradientNoise(screenPos) * 6.2831853f;
	float sinA, cosA;
	sincos(randomAngle, sinA, cosA);
	float2x2 rot = float2x2(cosA, -sinA, sinA, cosA);

	// 광원 크기가 있으면 가리는 물체까지의 거리로 반그림자 폭을 정한다(PCSS).
	float filterRadiusScale = texelSize.x * SHADOW_MIN_FILTER_TEXELS;
	const float sourceSize = max(light.SourceSize, 0.0f);
	// 반투명 캐스터는 불투명 섀도맵과 별개로 곱한다(원근 깊이도 같은 투영 값이라 그대로 비교한다).
	const float translucent = SampleTranslucentTransmittance(atlasUV, projection.z, depthBias, minUV, maxUV, rot, texelSize, filterRadiusScale);
	if (sourceSize > 0.0f)
	{
		float avgBlockerDepth = 0.0f;
		if (!FindBlocker(atlasProj, depthBias, texelSize * SHADOW_MAX_FILTER_TEXELS, rot, minUV, maxUV, shadowDims, avgBlockerDepth))
		{
			return translucent;
		}

		// 원근 투영의 w는 광원에서의 거리(뷰 z)이고, 받는 면에서 월드 1m는 아틀라스 UV로 0.25 * |행 0| / w다.
		const float receiverDepth = lightClip.w;
		const float blockerDepth = LinearizeShadowDepth(avgBlockerDepth, LOCAL_SHADOW_NEAR, max(light.Range, 0.1f));
		const float uvPerMeter = 0.25f * length(gLightingData.Shadow.SpotViewProjection[0].xyz) / receiverDepth;
		const float penumbra = ShadowPenumbraRadius(false, sourceSize, max(receiverDepth - blockerDepth, 0.0f), receiverDepth);
		filterRadiusScale = clamp(penumbra * uvPerMeter, texelSize.x * SHADOW_MIN_FILTER_TEXELS, texelSize.x * SHADOW_MAX_FILTER_TEXELS);
	}

	// 16-Tap Vogel Disk PCF 필터링
	float2 filterRadius = float2(filterRadiusScale, filterRadiusScale);
	float visibility = 0.0f;
	for (int i = 0; i < 16; ++i)
	{
		float2 sampleOffset = mul(rot, VOGEL_DISK_16[i]) * filterRadius;
		float2 sampleUV = clamp(atlasProj.xy + sampleOffset, minUV, maxUV);
		visibility += SampleShadowPCF2x2(sampleUV, projection.z, depthBias, shadowDims);
	}

	return visibility / 16.0f * translucent;
}

static const float3 CUBE_SAMPLE_OFFSETS[20] = {
	float3( 1,  1,  1), float3( 1, -1,  1), float3(-1, -1,  1), float3(-1,  1,  1),
	float3( 1,  1, -1), float3( 1, -1, -1), float3(-1, -1, -1), float3(-1,  1, -1),
	float3( 1,  1,  0), float3( 1, -1,  0), float3(-1, -1,  0), float3(-1,  1,  0),
	float3( 1,  0,  1), float3(-1,  0,  1), float3( 1,  0, -1), float3(-1,  0, -1),
	float3( 0,  1,  1), float3( 0, -1,  1), float3( 0, -1, -1), float3( 0,  1, -1)
};

float CalcPointShadowFactor(Light light, float3 worldPosition, float3 normal, float2 screenPos)
{
	if (!HasLightFlag(light.PackedFlags, LIGHT_FLAG_CAST_SHADOWS) ||
		GetLightType(light.PackedFlags) != LIGHT_TYPE_POINT ||
		gLightingData.Shadow.HasPointShadow < 0.5f)
	{
		return 1.0f;
	}

	float3 toLight = gLightingData.Shadow.PointLightPos - worldPosition;
	float currentDist = length(toLight);
	float farZ = gLightingData.Shadow.PointLightRange;

	if (currentDist >= farZ || currentDist <= 0.001f)
	{
		return 1.0f;
	}

	float3 lightDir = toLight / currentDist;
	float cosTheta = saturate(dot(normal, lightDir));
	float sinTheta = sqrt(max(1.0f - cosTheta * cosTheta, 0.0f));
	// 비선형 원근 뎁스에 맞추어 기본 바이어스를 0.0008f로 정밀화
	float depthBias = 0.0008f + 0.0015f * sinTheta;
	float3 biasedWorldPos = worldPosition + normal * 0.005f;
	float3 dirFromLight = biasedWorldPos - gLightingData.Shadow.PointLightPos;
	float zView = max(abs(dirFromLight.x), max(abs(dirFromLight.y), abs(dirFromLight.z)));
	const float nearZ = 0.05f;
	if (zView <= nearZ)
	{
		return 1.0f;
	}
	float projZ = (farZ / (farZ - nearZ)) * (1.0f - (nearZ / zView));

	// 큐브 한 면은 90도라 거리 zView에서 텍셀 하나가 2 * zView / 면 크기(m)다. 오프셋은 월드 거리(m)로 더한다.
	uint faceWidth, faceHeight;
	gPointShadowDepth.GetDimensions(faceWidth, faceHeight);
	const float texelWorld = 2.0f * zView / max((float)faceWidth, 1.0f);
	float filterWorld = texelWorld * SHADOW_MIN_FILTER_TEXELS;
	const float sourceSize = max(light.SourceSize, 0.0f);
	if (sourceSize > 0.0f)
	{
		// 가리는 물체 탐색. 꼭짓점 방향 8개를 쓴다.
		const float searchWorld = texelWorld * SHADOW_MAX_FILTER_TEXELS;
		float blockerDepthSum = 0.0f;
		float blockerCount = 0.0f;
		[unroll(8)]
		for (int j = 0; j < 8; ++j)
		{
			const float sampleDepth = gPointShadowDepth.SampleLevel(gBufferSampler, dirFromLight + CUBE_SAMPLE_OFFSETS[j] * (searchWorld * 0.57735f), 0).r;
			if (sampleDepth < projZ - depthBias)
			{
				blockerDepthSum += sampleDepth;
				blockerCount += 1.0f;
			}
		}
		if (blockerCount < 0.5f)
		{
			return 1.0f;
		}
		const float blockerDepth = LinearizeShadowDepth(blockerDepthSum / blockerCount, nearZ, farZ);
		const float penumbra = ShadowPenumbraRadius(false, sourceSize, max(zView - blockerDepth, 0.0f), zView);
		filterWorld = clamp(penumbra, texelWorld * SHADOW_MIN_FILTER_TEXELS, texelWorld * SHADOW_MAX_FILTER_TEXELS);
	}

	// 20-Tap PCF 필터링. 오프셋 길이가 1~1.73이라 옆 방향 반지름이 대략 filterWorld가 되도록 줄인다.
	const float diskRadius = filterWorld * 0.7071f;
	float visibility = 0.0f;
	[unroll(20)]
	for (int i = 0; i < 20; ++i)
	{
		float3 sampleDir = dirFromLight + CUBE_SAMPLE_OFFSETS[i] * diskRadius;
		float closestDepth = gPointShadowDepth.Sample(gBufferSampler, sampleDir).r;
		visibility += (projZ - depthBias <= closestDepth) ? 1.0f : 0.0f;
	}
	return visibility / 20.0f;
}
float CalcContactShadow(float3 worldPosition, float3 normal, float3 lightDirection, float2 screenPos)
{
	const float cameraDist = length(worldPosition - commonData.CameraPos);
	const float fadeStart = 15.0f;
	const float fadeEnd = 25.0f;
	if (cameraDist >= fadeEnd)
		return 1.0f;
	const float distanceWeight = 1.0f - smoothstep(fadeStart, fadeEnd, cameraDist);

	const float maxDistance = 0.12f; // 최대 12cm (초근접 접촉부에 집중)
	const int stepCount = 16;        // 16스텝 -> 스텝당 약 7.5mm로 정밀화
	const float thickness = 0.04f;   // 차폐 판정 두께 (4cm)
	const float stepSize = maxDistance / float(stepCount);

	const float dither = InterleavedGradientNoise(screenPos);
	const float normalOffset = max(0.002f, cameraDist * 0.001f);
	const float minDepthDiff = max(0.002f, cameraDist * 0.0015f);
	float3 rayPos = worldPosition + normal * normalOffset + lightDirection * (stepSize * dither);

	uint posW = 1u, posH = 1u;
	gDepth.GetDimensions(posW, posH);
	const float2 invDepthSize = 1.0f / float2(max(posW, 1u), max(posH, 1u));
	const int2 startPixel = int2(screenPos);

	float shadow = 1.0f;

	[unroll(16)]
	for (int i = 0; i < stepCount; ++i)
	{
		rayPos += lightDirection * stepSize;

		float4 clipPos = mul(commonData.ViewProjection, float4(rayPos, 1.0f));
		if (clipPos.w <= 0.0f) break;

		float2 uv = clipPos.xy / clipPos.w * float2(0.5f, -0.5f) + 0.5f;
		if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f) break;

		// 실루엣 보간 아티팩트를 피하기 위해 정수 텍셀 Load로 G-Buffer 깊이 조회
		int2 coord = clamp(int2(uv * float2(posW, posH)), int2(0, 0), int2(int(posW) - 1, int(posH) - 1));
		if (all(coord == startPixel))
			continue;

		float surfaceDepth = gDepth.Load(int3(coord, 0));
		if (surfaceDepth >= 0.99999f) continue;
		float3 surfacePos = ReconstructWorldPositionFromPixel(coord, invDepthSize, surfaceDepth);

		float rayDist = length(rayPos - commonData.CameraPos);
		float surfaceDist = length(surfacePos - commonData.CameraPos);
		float depthDiff = rayDist - surfaceDist;

		if (depthDiff > minDepthDiff && depthDiff < thickness)
		{
			float distFade = smoothstep(1.0f, 0.75f, float(i + 1) / float(stepCount));
			shadow = 1.0f - distFade * distanceWeight;
			break;
		}
	}

	return shadow;
}

// specularScale: 정반사에만 곱하는 배율(다중 산란 에너지 보정 × Cavity 차폐). 1이면 기존 결과와 같다.
// cavityOcclusion < 1(G-Buffer PBR.b < 0.5)인 미세 자갈 틈·암반 절리에는 저각 광원에서만 강해지는 방향성 미세 자기 그림자를 반영한다(중립 0.5 이상은 1.0으로 기존과 동일).
// anisotropy가 0이 아니면(Anisotropic 모델) 분포만 접선 anisotropyTangent 기준 이방성 GGX로 바꾼다.
float3 CalcLight(Light light, float3 worldPosition, float3 normal, float3 viewDirection, float3 albedo, float roughness, float metallic, float3 f0, float3 specularScale,
	float anisotropy = 0.0f, float3 anisotropyTangent = float3(1.0f, 0.0f, 0.0f), float cavityOcclusion = 1.0f)
{
	uint lightType = GetLightType(light.PackedFlags);
	bool affectsDiffuse = HasLightFlag(light.PackedFlags, LIGHT_FLAG_AFFECT_DIFFUSE);
	bool affectsSpecular = HasLightFlag(light.PackedFlags, LIGHT_FLAG_AFFECT_SPECULAR);
	float3 lightDirection;
	float attenuation;

	if (lightType == LIGHT_TYPE_DIRECTIONAL)
	{
		lightDirection = normalize(-light.Direction);
		attenuation = 1.0f;
	}
	else
	{
		float3 toLight = light.Position - worldPosition;
		float distanceToLight = length(toLight);
		if (distanceToLight < 0.0001f) return float3(0.0f, 0.0f, 0.0f);

		lightDirection = toLight / distanceToLight;
		attenuation = CalcAttenuation(light, distanceToLight);
		if (lightType == LIGHT_TYPE_SPOT)
		{
			attenuation *= CalcSpotFade(light, lightDirection);
		}
	}

	if (attenuation <= 0.0f) return float3(0.0f, 0.0f, 0.0f);

	float normalDotLight = max(dot(normal, lightDirection), 0.0f);
	if (normalDotLight <= 0.0f) return float3(0.0f, 0.0f, 0.0f);

	const float microHorizonShadow = cavityOcclusion < 0.999f
		? lerp(cavityOcclusion * cavityOcclusion, 1.0f, smoothstep(0.08f, 0.72f, normalDotLight) * 0.72f + 0.28f * cavityOcclusion)
		: 1.0f;

	float3 halfVector = normalize(viewDirection + lightDirection);
	float normalDotView = max(dot(normal, viewDirection), 0.0f);
	float ndf = anisotropy != 0.0f ? DistributionGGXAnisotropic(normal, halfVector, anisotropyTangent, roughness, anisotropy)
		: DistributionGGX(normal, halfVector, roughness);
	float geometry = GeometrySmith(normalDotView, normalDotLight, roughness);
	float3 fresnel = FresnelSchlick(max(dot(halfVector, viewDirection), 0.0f), f0);
	float3 specular = ndf * geometry * fresnel / max(4.0f * normalDotView * normalDotLight, 0.0001f);
	float3 diffuse = (1.0f - fresnel) * (1.0f - metallic) * albedo / PI;
	float3 radiance = light.Color * light.Intensity * attenuation * normalDotLight * microHorizonShadow;
	float3 result = float3(0.0f, 0.0f, 0.0f);

	if (affectsDiffuse) result += diffuse * radiance;
	if (affectsSpecular) result += specular * specularScale * radiance;
	return result;
}

float3 CalcToonLight(Light light, float3 worldPosition, float3 normal, float3 viewDirection, float3 albedo, float roughness, float metallic, float shadowFactor)
{
	uint lightType = GetLightType(light.PackedFlags);
	bool affectsDiffuse = HasLightFlag(light.PackedFlags, LIGHT_FLAG_AFFECT_DIFFUSE);
	bool affectsSpecular = HasLightFlag(light.PackedFlags, LIGHT_FLAG_AFFECT_SPECULAR);
	float3 lightDirection;
	float attenuation;

	if (lightType == LIGHT_TYPE_DIRECTIONAL)
	{
		lightDirection = normalize(-light.Direction);
		attenuation = 1.0f;
	}
	else
	{
		float3 toLight = light.Position - worldPosition;
		float distanceToLight = length(toLight);
		if (distanceToLight < 0.0001f) return float3(0.0f, 0.0f, 0.0f);

		lightDirection = toLight / distanceToLight;
		attenuation = CalcAttenuation(light, distanceToLight);
		if (lightType == LIGHT_TYPE_SPOT)
		{
			attenuation *= CalcSpotFade(light, lightDirection);
		}
	}

	if (attenuation <= 0.0f) return float3(0.0f, 0.0f, 0.0f);

	float rawNdotL = dot(normal, lightDirection);
	float ndotl = saturate(rawNdotL);
	float litFactor = ndotl * shadowFactor;

	// 3단계 셀 밴드 + 부드러운 전환 (그림자 -> 중간 음영 -> 밝은 면)
	float midBand = smoothstep(0.16f, 0.22f, litFactor);
	float highBand = smoothstep(0.52f, 0.60f, litFactor);
	float celDiffuse = midBand * 0.45f + highBand * 0.55f;

	float3 lightRadiance = light.Color * light.Intensity * attenuation;
	float3 result = float3(0.0f, 0.0f, 0.0f);

	if (affectsDiffuse)
	{
		result += (albedo / PI) * (1.0f - metallic * 0.5f) * celDiffuse * lightRadiance;
	}

	if (affectsSpecular && litFactor > 0.001f)
	{
		// 스타일라이즈드 스페큘러 하이라이트
		float3 halfVector = normalize(viewDirection + lightDirection);
		float ndoth = max(dot(normal, halfVector), 0.0f);
		float shininess = lerp(128.0f, 8.0f, roughness);
		float specRaw = pow(ndoth, shininess);
		float specBand = smoothstep(0.45f, 0.55f, specRaw) * (1.0f - roughness * 0.7f);
		float3 specTint = lerp(float3(1.0f, 1.0f, 1.0f), albedo, metallic);

		// 림 라이트 (실루엣 가장자리 하이라이트)
		float ndotv = saturate(dot(normal, viewDirection));
		float rimRaw = pow(1.0f - ndotv, 3.5f) * saturate(rawNdotL * 0.5f + 0.5f) * shadowFactor;
		float rimBand = smoothstep(0.35f, 0.55f, rimRaw) * 0.35f * (1.0f - roughness * 0.5f);

		result += (specTint * specBand + lerp(float3(1.0f, 1.0f, 1.0f), albedo, 0.35f) * rimBand) * lightRadiance;
	}

	return result;
}

// 반환값은 정반사 항이고, 확산·투과 항은 scatterDiffuse로 따로 돌려준다(화면 공간 산란이 확산만 번지게 하려는 분리다). 합치면 이전 반환값과 같다.
float3 CalcSubsurfaceLight(Light light, float3 worldPosition, float3 normal, float3 viewDirection, float3 albedo, float roughness, float metallic, float3 f0, float shadowFactor, float3 subsurfaceColor, out float3 scatterDiffuse)
{
	scatterDiffuse = float3(0.0f, 0.0f, 0.0f);
	uint lightType = GetLightType(light.PackedFlags);
	bool affectsDiffuse = HasLightFlag(light.PackedFlags, LIGHT_FLAG_AFFECT_DIFFUSE);
	bool affectsSpecular = HasLightFlag(light.PackedFlags, LIGHT_FLAG_AFFECT_SPECULAR);
	float3 lightDirection;
	float attenuation;

	if (lightType == LIGHT_TYPE_DIRECTIONAL)
	{
		lightDirection = normalize(-light.Direction);
		attenuation = 1.0f;
	}
	else
	{
		float3 toLight = light.Position - worldPosition;
		float distanceToLight = length(toLight);
		if (distanceToLight < 0.0001f) return float3(0.0f, 0.0f, 0.0f);

		lightDirection = toLight / distanceToLight;
		attenuation = CalcAttenuation(light, distanceToLight);
		if (lightType == LIGHT_TYPE_SPOT)
		{
			attenuation *= CalcSpotFade(light, lightDirection);
		}
	}

	if (attenuation <= 0.0f) return float3(0.0f, 0.0f, 0.0f);

	float rawNdotL = dot(normal, lightDirection);
	float ndotl = saturate(rawNdotL);
	float ndotv = saturate(dot(normal, viewDirection));
	float3 lightRadiance = light.Color * light.Intensity * attenuation;
	float3 result = float3(0.0f, 0.0f, 0.0f);

	if (affectsDiffuse)
	{
		// 1. Wrap Diffuse (표면 아래로 감싸지는 부드러운 확산광)
		const float wrap = 0.5f;
		float wrapDiffuse = saturate((rawNdotL + wrap) / ((1.0f + wrap) * (1.0f + wrap)));

		// 터미네이터 부근 피하 산란 채도 보정
		float scatterBand = smoothstep(-wrap, 0.0f, rawNdotL) * (1.0f - smoothstep(0.0f, wrap, rawNdotL));
		float3 sssTint = albedo * subsurfaceColor; // G-Buffer _ShadingData rgb, 기본 (1, 0.55, 0.40)
		float3 diffuseTerm = ((albedo / PI) * wrapDiffuse + (sssTint / PI) * scatterBand * 0.45f) * (1.0f - metallic);

		// 2. View-dependent Backlight Transmission (역광 투과)
		float3 backLightDir = normalize(lightDirection + normal * 0.35f);
		float backDotView = saturate(dot(viewDirection, -backLightDir));
		float transmission = pow(backDotView, 4.0f) * 0.65f * (1.0f - metallic);
		float3 transmissionTerm = (sssTint / PI) * transmission;

		// 3. Fresnel (표면 가장자리 산란 광택)
		float fresnelScatter = pow(1.0f - ndotv, 4.0f) * 0.25f * saturate(rawNdotL * 0.5f + 0.5f);
		float3 fresnelTerm = (albedo / PI) * fresnelScatter * (1.0f - metallic);

		// 등진 면(rawNdotL < 0)은 섀도맵이 자기 그림자로 0을 주므로, Wrap·투과가 만드는 부드러운 감김이 섀도맵의 계단 모양으로 잘린다.
		// N·L이 wrap(0.5) 아래로 갈수록 그림자를 약화한다. Wrap 확산은 N·L이 작은 양수에서도 램버트보다 훨씬 밝아서(예: N·L 0.1에서 약 2.7배)
		// 경계 부근의 섀도맵 계단이 그대로 드러나기 때문이다. N·L >= wrap인 정면은 그림자를 그대로 쓴다.
		const float wrapShadow = lerp(1.0f, shadowFactor, smoothstep(-wrap, wrap, rawNdotL));
		scatterDiffuse = (diffuseTerm + transmissionTerm + fresnelTerm) * lightRadiance * wrapShadow;
	}

	if (affectsSpecular && ndotl > 0.0f)
	{
		// 4. Stylized Gloss Highlight
		float3 halfVector = normalize(viewDirection + lightDirection);
		float ndoth = max(dot(normal, halfVector), 0.0f);
		float glossPower = lerp(96.0f, 12.0f, roughness);
		float glossRaw = pow(ndoth, glossPower);
		float stylizedGloss = lerp(glossRaw, smoothstep(0.25f, 0.55f, glossRaw), 0.5f) * (1.0f - roughness * 0.6f);
		float3 fresnel = FresnelSchlick(max(dot(halfVector, viewDirection), 0.0f), f0);

		result += fresnel * stylizedGloss * ndotl * lightRadiance * shadowFactor;
	}

	return result;
}

// 광원 방향과 감쇠. 영향이 없으면 false.
bool GetLightIncidence(Light light, float3 worldPosition, out float3 lightDirection, out float attenuation)
{
	lightDirection = normalize(-light.Direction);
	attenuation = 1.0f;
	if (GetLightType(light.PackedFlags) != LIGHT_TYPE_DIRECTIONAL)
	{
		float3 toLight = light.Position - worldPosition;
		float distanceToLight = length(toLight);
		if (distanceToLight < 0.0001f) return false;
		lightDirection = toLight / distanceToLight;
		attenuation = CalcAttenuation(light, distanceToLight);
		if (GetLightType(light.PackedFlags) == LIGHT_TYPE_SPOT)
			attenuation *= CalcSpotFade(light, lightDirection);
	}
	return attenuation > 0.0f;
}

// 얇은 잎의 역광 투과: 카드 뒤에서 들어온 빛(N·L < 0)이 잎 색으로 비쳐 나온다. 빛을 마주 볼수록 강하다.
// 세기 0.6과 시선 집중 지수 4는 화면 확인 전 시작값이다.
float3 CalcFoliageTransmission(Light light, float3 worldPosition, float3 normal, float3 viewDirection, float3 albedo)
{
	float3 lightDirection;
	float attenuation;
	if (!HasLightFlag(light.PackedFlags, LIGHT_FLAG_AFFECT_DIFFUSE) || !GetLightIncidence(light, worldPosition, lightDirection, attenuation))
		return float3(0.0f, 0.0f, 0.0f);
	const float back = saturate(-dot(normal, lightDirection));
	const float facing = lerp(0.3f, 1.0f, pow(saturate(dot(-viewDirection, lightDirection)), 4.0f));
	return (albedo / PI) * back * facing * 0.6f * light.Color * light.Intensity * attenuation;
}

// ClearCoat: 기본 층 위에 IOR 1.5(F0 0.04) 투명 코트의 GGX 반사를 더하고, 코트가 반사한 만큼 기본 층을 줄인다(Filament 방식).
float3 CalcClearCoatLight(Light light, float3 worldPosition, float3 normal, float3 viewDirection, float3 albedo, float roughness, float metallic, float3 f0, float3 specularScale, float coat, float coatRoughness)
{
	const float3 baseLight = CalcLight(light, worldPosition, normal, viewDirection, albedo, roughness, metallic, f0, specularScale);
	float3 lightDirection;
	float attenuation;
	if (!HasLightFlag(light.PackedFlags, LIGHT_FLAG_AFFECT_SPECULAR) || !GetLightIncidence(light, worldPosition, lightDirection, attenuation))
		return baseLight;
	const float normalDotLight = saturate(dot(normal, lightDirection));
	if (normalDotLight <= 0.0f) return baseLight;
	const float3 halfVector = normalize(viewDirection + lightDirection);
	const float normalDotView = max(dot(normal, viewDirection), 0.0001f);
	const float coatFresnel = FresnelSchlick(saturate(dot(halfVector, viewDirection)), float3(0.04f, 0.04f, 0.04f)).x * coat;
	const float coatSpecular = DistributionGGX(normal, halfVector, coatRoughness) * GeometrySmith(normalDotView, normalDotLight, coatRoughness) *
		coatFresnel / max(4.0f * normalDotView * normalDotLight, 0.0001f);
	return baseLight * (1.0f - coatFresnel) + coatSpecular * light.Color * light.Intensity * attenuation * normalDotLight;
}

// Cloth: 정반사를 Charlie 시트 분포와 Neubelt 가시성으로 바꾸고 시트 색을 반사율로 쓴다(Filament cloth).
float3 CalcClothLight(Light light, float3 worldPosition, float3 normal, float3 viewDirection, float3 albedo, float roughness, float3 sheenColor)
{
	float3 lightDirection;
	float attenuation;
	if (!GetLightIncidence(light, worldPosition, lightDirection, attenuation)) return float3(0.0f, 0.0f, 0.0f);
	const float normalDotLight = saturate(dot(normal, lightDirection));
	if (normalDotLight <= 0.0f) return float3(0.0f, 0.0f, 0.0f);
	const float normalDotView = max(dot(normal, viewDirection), 0.0001f);
	const float normalDotHalf = saturate(dot(normal, normalize(viewDirection + lightDirection)));
	const float invAlpha = 1.0f / max(roughness * roughness, 0.0001f);
	const float sin2h = max(1.0f - normalDotHalf * normalDotHalf, 0.0078125f);
	const float sheenDistribution = (2.0f + invAlpha) * pow(sin2h, invAlpha * 0.5f) / (2.0f * PI);
	const float sheenVisibility = 1.0f / (4.0f * (normalDotLight + normalDotView - normalDotLight * normalDotView));
	const float3 radiance = light.Color * light.Intensity * attenuation * normalDotLight;
	float3 result = float3(0.0f, 0.0f, 0.0f);
	if (HasLightFlag(light.PackedFlags, LIGHT_FLAG_AFFECT_DIFFUSE)) result += albedo / PI * radiance;
	if (HasLightFlag(light.PackedFlags, LIGHT_FLAG_AFFECT_SPECULAR)) result += sheenColor * sheenDistribution * sheenVisibility * radiance;
	return result;
}

// 프로젝트 셰이딩 모델(G13, 번호 8~15). 프로젝트 조명 셰이더가 BAM_PROJECT_SHADING_MODELS를 include 파일 이름으로 정의하고
// 이 파일을 include하면, 그 파일의 ProjectDirectLight·ProjectAmbientLight가 8~15를 그린다. 엔진 빌드에서는 정의하지 않는다.
#ifdef BAM_PROJECT_SHADING_MODELS
struct ProjectShadingInput
{
    float3 WorldPosition;
    float3 Normal;
    float3 ViewDirection;
    float3 Albedo;
    float Roughness;
    float Metallic;
    float3 F0;
    float4 ShadingData; // RT5 원본(0~1 고정 전). rgb 해석은 모델이 정한다. a = Specular Level
    float2 PixelPosition;
};
// 필요 함수: float3 ProjectDirectLight(uint model, ProjectShadingInput s, Light light, float shadowFactor)
//            void ProjectAmbientLight(uint model, ProjectShadingInput s, inout float3 diffuseIBL, inout float3 specularIBL)
#include BAM_PROJECT_SHADING_MODELS
#endif

float CalcCloudShadowFactor(float3 worldPosition, float3 toLight)
{
	VolumetricCloudData cloud = gLightingData.Cloud;
	float extinctionCoeff = max(cloud.ExtinctionFactor, 0.0f) * 0.004f;

	if (cloud.EnableClouds == 0u || cloud.CloudCoverage <= 0.0f || cloud.CloudDensity <= 0.0f ||
		cloud.LayerHeight <= 0.0f || cloud.TracingMaxDistance <= 0.0f || extinctionCoeff <= 0.0f)
	{
		return 1.0f;
	}

	float planetRadius = gLightingData.PlanetRadius;
	float sunLength = length(toLight);
	if (planetRadius <= 0.0f || sunLength <= 0.0001f || toLight.y <= 0.0f)
		return 1.0f;

	float3 sunDirection = toLight / sunLength;
	float layerBottom = planetRadius + cloud.LayerBottomAltitude;
	float layerTop = layerBottom + cloud.LayerHeight;

	float3 planetPosition = worldPosition + float3(0.0f, planetRadius, 0.0f);
	float tTopNear, tTopFar;
	if (!IntersectSphere(planetPosition, sunDirection, layerTop, tTopNear, tTopFar) || tTopFar <= 0.0f)
		return 1.0f;

	float tStart = max(tTopNear, 0.0f);
	float tBottomNear, tBottomFar;
	if (IntersectSphere(planetPosition, sunDirection, layerBottom, tBottomNear, tBottomFar) && tBottomFar > tStart)
	{
		if (tBottomNear > tStart)
			tTopFar = min(tTopFar, tBottomNear);
		else
			tStart = tBottomFar;
	}
	float pathLength = tTopFar - tStart;
	if (pathLength <= 0.0f)
		return 1.0f;

	// shortcut: one density sample near the cloud base, add integration if low sun exposes missing coverage.
	float3 samplePosition = planetPosition + sunDirection * (tStart + pathLength * 0.3f);
	float3 windOffset = GetCloudWindOffset(cloud, commonData.Time);
	float density = SampleCloudDensity(samplePosition, layerBottom, layerTop, cloud, windOffset, commonData.Time,
		gCloudBaseShape, gCloudWeatherMap, gCloudSampler, 0.0f);
	float opticalDepth = density * extinctionCoeff * min(pathLength, cloud.LayerHeight * 4.0f) * gLightingData.CloudShadowScale;
	float strength = gLightingData.CloudShadowStrength * smoothstep(0.0f, 0.07f, sunDirection.y);
	return lerp(1.0f, exp(-opticalDepth), strength);
}

// SV_TARGET1은 Subsurface 확산광(rgb, 거리 감쇠까지 적용)과 마스크(a)다. 분리를 쓰지 않으면 모두 0이다.
struct PS_OUTPUT
{
    float4 Color : SV_TARGET0;
    float4 ScatterDiffuse : SV_TARGET1;
};

PS_OUTPUT MakeOutput(float4 color)
{
    PS_OUTPUT output;
    output.Color = color;
    output.ScatterDiffuse = float4(0.0f, 0.0f, 0.0f, 0.0f);
    return output;
}

// 대기 원근과 안개: 색에 대해 아핀(c × 투과 + 더해지는 값)이라, 확산 몫만 같은 변환으로 줄일 수 있다.
PS_OUTPUT MakeDiagnosticOutput(float3 color, float tag)
{
    PS_OUTPUT output = MakeOutput(float4(color, tag));
    // Independent MRT1 signature. Normal lighting does not write this pattern.
    output.ScatterDiffuse = float4(commonData.WorldStampPadding.x == 0x42414D46u ? 0.125f : 0.25f, 0.375f, 0.875f, tag);
    return output;
}

float3 ApplyDistanceEffects(float3 color, float3 worldPosition, out float3 distanceTransmission)
{
    float3 aerialTransmission;
    color = ApplyAerialPerspectiveWithTransmission(color, worldPosition, commonData.CameraPos, gLightingData.Aerial, gBufferSampler, 0.0f, 1.0f, aerialTransmission);
    const float4 fog = CalculateFog(worldPosition, commonData.CameraPos);
    distanceTransmission = aerialTransmission * (1.0f - fog.a);
    return lerp(color, fog.rgb, fog.a);
}

// Diagnostic matrix fingerprint: order-independent, same mixing as the CPU log.
float3 LightingMatrixFingerprint(float4x4 value)
{
    uint hash = 0u;
    [unroll] for (uint c = 0u; c < 4u; ++c)
    {
        [unroll] for (uint r = 0u; r < 4u; ++r)
        {
            uint bits = asuint(value[c][r]);
            bits = (bits ^ (bits >> 16u)) * 0x045d9f3bu;
            bits = (bits ^ (bits >> 16u)) * 0x045d9f3bu;
            hash += bits ^ (bits >> 16u);
        }
    }
    return float3(hash & 255u, (hash >> 8u) & 255u, (hash >> 16u) & 255u) / 255.0f;
}

PS_OUTPUT main(PS_INPUT input)
{
    int3 pixelCoord = int3(int2(input.Position.xy), 0);
    const uint lightingWord = gLightingData.DebugModeAndFrameSlot;
    const uint lightingDiagnosticMode = lightingWord & 0xffu;
    const uint cameraWord = commonData.WorldStampPadding.y;
    if (commonData.WorldStampPadding.x == 0x42414D46u && cameraWord != lightingWord)
    {
        // Independent camera CBV was observed, but the lighting CBV differs.
        // Preserve the observed GPU mode/slot and nonce in exact binary fractions.
        const float cameraTag = float((cameraWord & 0xffu) + 1u + 64u * ((cameraWord >> 8u) & 1u)) / 128.0f;
        PS_OUTPUT mismatch = MakeOutput(float4(0.875f, float(lightingWord & 0xffu) / 256.0f,
            float((lightingWord >> 8u) & 0xffu) / 256.0f, cameraTag));
        mismatch.ScatterDiffuse = float4(0.9375f, float((lightingWord >> 16u) & 0xffu) / 256.0f,
            float(lightingWord >> 24u) / 256.0f, cameraTag);
        return mismatch;
    }

    // Bypass all shading and optionally the coverage discard. Inspect the raw LightingColor target.
    // Diagnostic-only alpha tag records the actual branch and GPU-read frame-slot bit.
    const float diagnosticTag = float(lightingDiagnosticMode + 1u + 64u * ((gLightingData.DebugModeAndFrameSlot >> 8u) & 1u)) / 128.0f;
    if (lightingDiagnosticMode == 13u || lightingDiagnosticMode == 35u) return MakeDiagnosticOutput(0.25f.xxx, diagnosticTag);
    float4 diffuseSample = gDiffuse.Load(pixelCoord);
    if (lightingDiagnosticMode == 14u) return MakeOutput(float4(diffuseSample.a < 0.01f ? float3(1,0,1) : diffuseSample.rgb, 1.0f));
    if (lightingDiagnosticMode == 15u) return MakeOutput(float4(gNormal.Load(pixelCoord).rgb, 1.0f));
    if (lightingDiagnosticMode == 16u)
    {
        const float d = gDepth.Load(pixelCoord);
        return MakeOutput(float4(saturate((1.0f - d) * 128.0f), frac(d * 4096.0f), d, 1.0f));
    }
    if (diffuseSample.a < 0.01f)
        discard;

    float4 normalSample = gNormal.Load(pixelCoord);
    uint packedData = UnpackShadingData(normalSample.a);
    uint shadingModel = packedData & SHADING_MODEL_MASK;
    bool receiveShadow = (packedData & FLAG_RECEIVE_SHADOWS) != 0u && lightingDiagnosticMode != 22u;

    float3 albedo = diffuseSample.rgb;
    float3 emission = clamp(gEmission.Load(pixelCoord).rgb, 0.0f, 65000.0f); // 부동소수점 타깃이라 NaN·무한대가 들어올 수 있다.

	// [진단 & Unlit 처리]: 스프라이트는 원본 텍스처 색상 그대로 출력
    if (shadingModel == SHADING_MODEL_UNLIT)
    {
		// [TEST]: 만약 분기 진입 여부를 눈으로 확인하고 싶다면 아래 주석을 켜보세요 (형광 초록으로 출력됨)
		// return float4(0.0f, 1.0f, 0.0f, 1.0f);

        return MakeOutput(float4(albedo + emission, diffuseSample.a));
    }

    float3 normal = normalize(normalSample.rgb * 2.0f - 1.0f);
    float4 pbr = gPBR.Load(pixelCoord);
    uint depthW = 1u, depthH = 1u;
    gDepth.GetDimensions(depthW, depthH);
    float3 worldPosition = ReconstructWorldPositionFromPixel(pixelCoord.xy, 1.0f / float2(max(depthW, 1u), max(depthH, 1u)), gDepth.Load(pixelCoord));
    float roughness = max(pbr.r, 0.04f);
    float metallic = pbr.g;
    float ambientOcclusion = pbr.a;
    // Feature (3) U2-4.4..U2-4.6: Shoreline & waterfall rock animated water film (zero-cost early-out when disabled)
    if (gLightingData.WetnessFilmStrength > 0.001f &&
        shadingModel != SHADING_MODEL_TOON &&
        shadingModel != SHADING_MODEL_SUBSURFACE &&
        shadingModel != SHADING_MODEL_CLOTH)
    {
        ApplyWaterFilmWetness(albedo, roughness, normal, metallic, worldPosition, commonData.Time,
            gLightingData.ShoreSdfDomain, gLightingData.ShoreSdfTex,
            gLightingData.WetnessFilmStrength, gLightingData.WetnessStreakSpeed);
    }
    const bool isOrthographic = abs(commonData.Projection[3][3]) > 0.5f;
    float3 viewDirection = isOrthographic
        ? -normalize(float3(commonData.InvView[0][2], commonData.InvView[1][2], commonData.InvView[2][2]))
        : normalize(commonData.CameraPos - worldPosition);
    // RT5가 RGBA16F라(G12) 이전 RGBA8이 저장 때 하던 0~1 고정을 여기서 한다. 이방성 세기(r)만 부호를 가진다.
    const float4 rawShadingData = gShadingData.Load(pixelCoord);
    // Subsurface의 rgb는 색 × 세기(SubsurfaceStrength)라 1을 넘을 수 있어 0~4로 둔다.
    const float4 shadingData = shadingModel == SHADING_MODEL_SUBSURFACE ? float4(clamp(rawShadingData.rgb, 0.0f, 4.0f), saturate(rawShadingData.a))
        : float4(shadingModel == SHADING_MODEL_ANISOTROPIC ? rawShadingData.r : saturate(rawShadingData.r), saturate(rawShadingData.gba));
    float3 f0 = lerp((0.08f * shadingData.a).xxx, albedo, metallic);
    // 등록되지 않은 모델 번호(7, 프로젝트 조명 셰이더가 없으면 8~15도)는 DefaultLit로 그린다.
#ifdef BAM_PROJECT_SHADING_MODELS
    if (shadingModel > SHADING_MODEL_ANISOTROPIC && shadingModel < SHADING_MODEL_PROJECT_FIRST) shadingModel = SHADING_MODEL_DEFAULT_LIT;
#else
    if (shadingModel > SHADING_MODEL_ANISOTROPIC) shadingModel = SHADING_MODEL_DEFAULT_LIT;
#endif
    // 이방성(G12): RT5 r = 세기, g = 법선 기준 틀의 접선 회전각. 다른 모델은 0이라 기존 결과와 같다.
    const float anisotropy = shadingModel == SHADING_MODEL_ANISOTROPIC ? clamp(shadingData.r, -1.0f, 1.0f) : 0.0f;
    const float3 anisotropyTangent = DecodeAnisotropyTangent(normal, shadingData.g);
    const float3 specularNormal = AnisotropicBentNormal(normal, viewDirection, anisotropyTangent, roughness, anisotropy);
#ifdef BAM_PROJECT_SHADING_MODELS
    ProjectShadingInput projectInput;
    projectInput.WorldPosition = worldPosition;
    projectInput.Normal = normal;
    projectInput.ViewDirection = viewDirection;
    projectInput.Albedo = albedo;
    projectInput.Roughness = roughness;
    projectInput.Metallic = metallic;
    projectInput.F0 = f0;
    projectInput.ShadingData = rawShadingData;
    projectInput.PixelPosition = input.Position.xy;
#endif
    const float clearCoat = shadingModel == SHADING_MODEL_CLEAR_COAT ? shadingData.r : 0.0f;
    const float clearCoatRoughness = max(shadingData.g, 0.04f);
    // 시트 환경광은 시트 색을 F0로 쓰는 근사다(전용 DFG 항 없음).
    if (shadingModel == SHADING_MODEL_CLOTH) f0 = shadingData.rgb;
    float normalDotView = max(dot(normal, viewDirection), 0.0f);
    // Cavity(G-Buffer PBR.b): 기본값 0.5 이상은 영향 없음, 그 아래는 틈새로 보고 정반사와 환경 확산광을 줄인다.
    // 0.5를 중립으로 두므로 Cavity를 쓰지 않는 재질(기본 0.5)·지형(0.5)·데칼(1.0)은 결과가 바뀌지 않는다.
    const float cavityOcclusion = saturate(pbr.b * 2.0f);
    // 다중 산란 에너지 보정(Fdez-Agüera 2019, Filament 방식): 단일 산란 GGX가 잃는 에너지를 F0 비율로 되돌린다.
    // 방향 반사율 Ess는 EnvBRDFApprox(F0=1)의 scale+bias다. 거친 금속에서 최대 약 2.2배, 매끈하거나 비금속이면 거의 1이다.
    // 툰 셰이딩은 양식화된 결과를 유지하도록 보정하지 않는다.
    const float singleScatterEnergy = max(EnvBRDFApprox(float3(1.0f, 1.0f, 1.0f), roughness, normalDotView).x, 0.1f);
    const float3 energyCompensation = shadingModel == SHADING_MODEL_TOON ? float3(1.0f, 1.0f, 1.0f)
        : 1.0f + f0 * (1.0f / singleScatterEnergy - 1.0f);
    const float3 specularScale = energyCompensation * cavityOcclusion;
    float3 directLighting = float3(0.0f, 0.0f, 0.0f);
    const bool fullShadowDiagnostic = lightingDiagnosticMode >= 32u && lightingDiagnosticMode <= 34u;
    const bool lightingDiagnostic = lightingDiagnosticMode == 1u || fullShadowDiagnostic;
    float directionalVisibility = 1.0f;
    float3 debugShadow = float3(1.0f, 1.0f, 0.0f);
    float3 debugOwner = 0.0f.xxx;
    float3 debugProjection = 0.0f.xxx;
    float3 debugSample = 0.0f.xxx;
    float debugCascade = -1.0f;
    float debugReceiverDepth = -1.0f;
    float2 debugRawUV = -1.0f.xx;
    float debugIndependentDepth = -1.0f;
    float3 scatterDirectDiffuse = float3(0.0f, 0.0f, 0.0f); // Subsurface의 직접광 확산·투과 몫(분리할 때만 directLighting 밖에 둔다)
    const bool separateScatter = gLightingData.UseSubsurfaceScattering != 0u && shadingModel == SHADING_MODEL_SUBSURFACE;
    float3 skyDiffuseIrradiance = float3(0.0f, 0.0f, 0.0f);
    float3 skySpecularRadiance = float3(0.0f, 0.0f, 0.0f);
    bool hasSkyLight = false;
    const bool hasRaytracedShadow = lightingDiagnosticMode != 18u && gLightingData.RaytracedShadowLights.x != INVALID_LIGHT_INDEX;
    const float4 raytracedShadow = hasRaytracedShadow ? gRaytracedShadowMask.Load(pixelCoord) : float4(1.0f, 1.0f, 1.0f, 1.0f);
#if !defined(_WEBGPU_)
    const bool hasVsmShadow = (lightingDiagnosticMode == 0u || lightingDiagnosticMode == 25u) &&
        gLightingData.VSMShadowMaskTex != 0xFFFFFFFFu && ((gLightingData.VSMFlagsAndDebug & 1u) != 0u);
    const float4 vsmShadowSample = hasVsmShadow
        ? g_BindlessTextures2D[NonUniformResourceIndex(gLightingData.VSMShadowMaskTex)].Load(pixelCoord)
        : float4(1.0f, 1.0f, 1.0f, 1.0f);
    const uint vsmDebugView = hasVsmShadow ? ((gLightingData.VSMFlagsAndDebug >> 16u) & 0xFu) : 0u;
#else
    const bool hasVsmShadow = false;
    const float4 vsmShadowSample = float4(1.0f, 1.0f, 1.0f, 1.0f);
    const uint vsmDebugView = 0u;
#endif
    if (vsmDebugView == 1u)
        return MakeOutput(float4(saturate(vsmShadowSample.r).xxx, diffuseSample.a));
    if (vsmDebugView == 2u)
    {
        static const float3 kVsmLevelColors[7] = {
            float3(0.95f, 0.22f, 0.22f), // L0: 16m
            float3(0.95f, 0.58f, 0.15f), // L1: 32m
            float3(0.92f, 0.90f, 0.20f), // L2: 64m
            float3(0.22f, 0.85f, 0.35f), // L3: 128m
            float3(0.18f, 0.78f, 0.90f), // L4: 256m
            float3(0.32f, 0.45f, 0.96f), // L5: 512m
            float3(0.75f, 0.32f, 0.92f)  // L6: 1024m
        };
        const uint lvl = min(uint(saturate(vsmShadowSample.a) * 7.0f + 0.01f), 6u);
        const float vis = saturate(vsmShadowSample.r);
        return MakeOutput(float4(lerp(albedo * (0.25f + 0.75f * vis), kVsmLevelColors[lvl] * (0.35f + 0.65f * vis), 0.55f), diffuseSample.a));
    }
    if (vsmDebugView == 3u)
        return MakeOutput(float4(saturate(vsmShadowSample.r), saturate(vsmShadowSample.g), saturate(vsmShadowSample.a), diffuseSample.a));
#if !defined(_WEBGPU_)
    const uint visBufDebugView = (lightingDiagnosticMode == 0u && gLightingData.VisBufOverlayTex != 0xFFFFFFFFu &&
        (gLightingData.VisBufFlagsAndDebug & 1u) != 0u) ? ((gLightingData.VisBufFlagsAndDebug >> 16u) & 0xFu) : 0u;
    if (visBufDebugView > 0u)
    {
        const float4 visSample = g_BindlessTextures2D[NonUniformResourceIndex(gLightingData.VisBufOverlayTex)].Load(pixelCoord);
        if (visSample.a > 0.5f)
            return MakeOutput(float4(visSample.rgb, diffuseSample.a));
    }
#endif
    uint numLights = gLightBuffer.Load(0u);
    if (lightingDiagnosticMode == 26u)
    {
        uint byteCount;
        gLightBuffer.GetDimensions(byteCount);
        const uint capacity = (byteCount >= LIGHT_BUFFER_HEADER_SIZE) ? (byteCount - LIGHT_BUFFER_HEADER_SIZE) / LIGHT_BUFFER_STRIDE : 0u;
        const bool invalidOwner = (gLightingData.CascadeShadowLight != INVALID_LIGHT_INDEX && gLightingData.CascadeShadowLight >= numLights) ||
            (gLightingData.SpotShadowLight != INVALID_LIGHT_INDEX && gLightingData.SpotShadowLight >= numLights) ||
            (gLightingData.PointShadowLight != INVALID_LIGHT_INDEX && gLightingData.PointShadowLight >= numLights);
        return MakeOutput(float4((numLights > capacity || invalidOwner) ? float3(1,0,0) : float3(saturate(float(numLights) / 16.0f), 0.5f, 0.0f), 1.0f));
    }

    uint loopCount = 0u;
    uint tileStart = 0u;
    bool useTiled = (gLightingData.UseTiledCulling != 0u);
    uint tileLightCount = 0u;
    if (useTiled)
    {
        uint width = depthW, height = depthH;
        uint tilesX = (width + 15u) / 16u;
        uint2 tileCoord = uint2(input.Position.xy) / 16u;
        uint tileIndex = tileCoord.y * tilesX + tileCoord.x;
        uint2 tileInfo = gTileLightGrid[tileIndex];
        tileLightCount = tileInfo.y;
        if (tileInfo.y > 256u)
        {
            // [A06 본체] 타일 광원 용량(256개) 초과 시 안전한 전체 순회 폴백
            // 타일 인덱스 리스트에 담기지 못한 257번째 이후 광원의 조도 누락을 방지하기 위해
            // 해당 타일에 한해 전체 광원 버퍼를 직접 순회한다.
            useTiled = false;
            loopCount = numLights;
        }
        else
        {
            tileStart = tileInfo.x;
            loopCount = tileInfo.y;
        }
    }
    else
    {
        // 독립 프리뷰 모드(Thumbnail, MatPreview) 또는 타일 컬링 미사용: 전체 광원 직접 순회
        loopCount = numLights;
        tileLightCount = numLights;
    }
    for (uint i = 0u; i < loopCount; ++i)
    {
        uint lightIndex = useTiled ? gTileLightIndexList[tileStart + i] : i;
        Light light = LoadLight(lightIndex);
        if (!HasLightFlag(light.PackedFlags, LIGHT_FLAG_USE_IN_DEFERRED))
            continue;
        uint lightType = GetLightType(light.PackedFlags);
        if (lightType == LIGHT_TYPE_SKY)
        {
            hasSkyLight = true;
            float indirect = max(light.Range, 0.0f) * max(light.Intensity, 0.0f);
            float3 zenith = max(light.Color, float3(0.0f, 0.0f, 0.0f));
            float3 ground = max(light.AttenuationCoeff, float3(0.0f, 0.0f, 0.0f));
            float3 skyDir = normalize(light.Direction);

            // 1. Diffuse Irradiance (표면 법선 방향 반구 적분)
            if (HasLightFlag(light.PackedFlags, LIGHT_FLAG_AFFECT_DIFFUSE))
            {
                float hemiDiff = saturate(dot(normal, skyDir) * 0.5f + 0.5f);
                skyDiffuseIrradiance += lerp(ground, zenith, hemiDiff) * indirect;
            }

            // 2. Specular Prefiltered Radiance (반사 벡터 및 거칠기 기반 수렴)
            if (HasLightFlag(light.PackedFlags, LIGHT_FLAG_AFFECT_SPECULAR))
            {
                float3 reflectDir = reflect(-viewDirection, specularNormal);
                float hemiSpec = saturate(dot(reflectDir, skyDir) * 0.5f + 0.5f);
                float3 rawSkyColor = lerp(ground, zenith, hemiSpec);
                float3 avgSky = (zenith + ground) * 0.5f;
                // 거칠기가 커질수록 반사광이 주변 평균색(블러)으로 수렴
                skySpecularRadiance += lerp(rawSkyColor, avgSky, roughness * roughness) * indirect;
            }
            continue;
        }

		float shadowFactor = 1.0f;
        if (receiveShadow && HasLightFlag(light.PackedFlags, LIGHT_FLAG_CAST_SHADOWS))
        {
            // 섀도맵은 소유한 광원만 읽는다. 레이트레이싱하는 광원의 섀도맵에는 TLAS 미지원 캐스터(스킨드 등)만
            // 남으므로 두 결과를 합친다. 둘 다 없는 광원은 그림자가 없다.
            const bool ownsShadowMap = lightIndex == gLightingData.CascadeShadowLight ||
                lightIndex == gLightingData.SpotShadowLight || lightIndex == gLightingData.PointShadowLight;
            const bool4 raytracedChannel = lightingDiagnosticMode != 18u ?
                (gLightingData.RaytracedShadowLights == uint4(lightIndex, lightIndex, lightIndex, lightIndex)) : bool4(false, false, false, false);
            if (ownsShadowMap || any(raytracedChannel))
            {
                float rawShadow = 1.0f;
                const bool isFoliageShadow = (shadingModel == SHADING_MODEL_SUBSURFACE) || ((packedData & FLAG_FOLIAGE_TRANSMISSION) != 0u);
                const float3 shadowBiasNormal = (isFoliageShadow && lightType == LIGHT_TYPE_DIRECTIONAL)
                    ? normalize(lerp(normal, normalize(-light.Direction), 0.70f))
                    : normal;
                if (lightIndex == gLightingData.CascadeShadowLight)
                    rawShadow = hasVsmShadow ? saturate(vsmShadowSample.r) : CalcShadowFactor(light, worldPosition, shadowBiasNormal, input.Position.xy, isFoliageShadow);
                else if (lightIndex == gLightingData.SpotShadowLight && lightingDiagnosticMode != 19u)
                    rawShadow = hasVsmShadow ? min(CalcSpotShadowFactor(light, worldPosition, normal, input.Position.xy), saturate(vsmShadowSample.g)) : CalcSpotShadowFactor(light, worldPosition, normal, input.Position.xy);
                else if (lightIndex == gLightingData.PointShadowLight && lightingDiagnosticMode != 20u)
                    rawShadow = hasVsmShadow ? min(CalcPointShadowFactor(light, worldPosition, normal, input.Position.xy), saturate(vsmShadowSample.g)) : CalcPointShadowFactor(light, worldPosition, normal, input.Position.xy);

                if (raytracedChannel.x) rawShadow = min(rawShadow, raytracedShadow.x);
                if (raytracedChannel.y) rawShadow = min(rawShadow, raytracedShadow.y);
                if (raytracedChannel.z) rawShadow = min(rawShadow, raytracedShadow.z);
                if (raytracedChannel.w) rawShadow = min(rawShadow, raytracedShadow.w);

                // Subsurface·식생은 Wrap 확산과 얇은 양면 잎 구조 때문에 스크린 공간 접촉 그림자(7.5mm 스텝)가 계단·점멸을 만든다.
                if (lightType == LIGHT_TYPE_DIRECTIONAL && !isFoliageShadow && lightingDiagnosticMode != 17u)
                {
                    // 접촉 그림자를 부드럽게 감쇠(최대 85% 차폐)하여 주 그림자와 자연스럽게 합성
                    float contactShadow = CalcContactShadow(worldPosition, normal, normalize(-light.Direction), input.Position.xy);
                    rawShadow = min(rawShadow, lerp(0.15f, 1.0f, contactShadow));
                }
                shadowFactor = lerp(1.0f - light.ShadowStrength, 1.0f, rawShadow);
            }
            else if (hasVsmShadow && (lightType == LIGHT_TYPE_SPOT || lightType == LIGHT_TYPE_POINT))
            {
                shadowFactor = lerp(1.0f - light.ShadowStrength, 1.0f, saturate(vsmShadowSample.g));
            }
        }

        float cloudShadow = 1.0f;
        [branch]
        if (receiveShadow && lightIndex == gLightingData.CloudShadowLight && light.Intensity > 0.0f)
            cloudShadow = CalcCloudShadowFactor(worldPosition, -light.Direction);
        if (lightingDiagnostic && lightType == LIGHT_TYPE_DIRECTIONAL && (!fullShadowDiagnostic || lightIndex == gLightingData.CascadeShadowLight))
        {
            debugShadow = float3(shadowFactor, cloudShadow, 1.0f);
            debugOwner = float3(lightIndex == gLightingData.CascadeShadowLight ? 1.0f : 0.0f, any(gLightingData.RaytracedShadowLights == lightIndex.xxxx) ? 1.0f : 0.0f, gLightingData.UseTranslucentShadow != 0u ? 1.0f : 0.0f);
            uint c = 0u;
            float vd = mul(commonData.View,float4(worldPosition,1.0f)).z;
            if (vd > gLightingData.Shadow.CascadeSplits.y) c = 2u;
            else if (vd > gLightingData.Shadow.CascadeSplits.x) c = 1u;
            float4 lp = mul(gLightingData.Shadow.LightViewProjections[c],float4(worldPosition,1.0f));
            float3 pos = lp.xyz / max(lp.w,0.0001f);
            float2 uv = (pos.xy*float2(0.5f,-0.5f)+0.5f)*0.5f + float2((c%2u)*0.5f,(c/2u)*0.5f);
            uint dw,dh; gShadowDepth.GetDimensions(dw,dh);
            debugProjection = float3(saturate(uv),saturate(pos.z));
            debugCascade = float(c);
            debugReceiverDepth = pos.z;
            debugRawUV = uv;
            if (dw>0u && dh>0u)
            {
                int2 coord = int2(clamp(uv*float2(dw,dh),0.0f.xx,float2(dw-1u,dh-1u)));
                float depth = gShadowDepth.Load(int3(coord,0)).r;
                if (lightingDiagnosticMode == 34u)
                {
                    uint aw, ah;
                    gDiagnosticShadowAtlas.GetDimensions(aw, ah);
                    if (aw == dw && ah == dh)
                        debugIndependentDepth = gDiagnosticShadowAtlas.Load(int3(coord,0));
                }
                float transmittance = 1.0f;
                if (gLightingData.UseTranslucentShadow != 0u)
                {
                    uint tw, th; gShadowTransmittance.GetDimensions(tw, th);
                    if (tw > 0u && th > 0u)
                    {
                        int2 transCoord = int2(clamp(uv*float2(tw,th),0.0f.xx,float2(tw-1u,th-1u)));
                        float4 trans = gShadowTransmittance.Load(int3(transCoord,0));
                        transmittance = trans.a < pos.z ? trans.r : 1.0f;
                    }
                }
                debugSample = float3(depth, saturate(pos.z), transmittance);
            }
        }
        shadowFactor *= cloudShadow;
        if ((lightingDiagnosticMode == 25u || fullShadowDiagnostic) && lightType == LIGHT_TYPE_DIRECTIONAL)
            directionalVisibility = min(directionalVisibility, shadowFactor);

        if (shadingModel == SHADING_MODEL_TOON)
        {
            directLighting += CalcToonLight(light, worldPosition, normal, viewDirection, albedo, roughness, metallic, shadowFactor);
        }
        else if (shadingModel == SHADING_MODEL_SUBSURFACE)
        {
            float3 scatterDiffuse;
            directLighting += CalcSubsurfaceLight(light, worldPosition, normal, viewDirection, albedo, roughness, metallic, f0, shadowFactor, shadingData.rgb, scatterDiffuse);
            if (separateScatter) scatterDirectDiffuse += scatterDiffuse;
            else directLighting += scatterDiffuse;
        }
        else if (shadingModel == SHADING_MODEL_CLEAR_COAT)
        {
            directLighting += CalcClearCoatLight(light, worldPosition, normal, viewDirection, albedo, roughness, metallic, f0, specularScale,
                clearCoat, clearCoatRoughness) * shadowFactor;
        }
#ifdef BAM_PROJECT_SHADING_MODELS
        else if (shadingModel >= SHADING_MODEL_PROJECT_FIRST)
        {
            directLighting += ProjectDirectLight(shadingModel, projectInput, light, shadowFactor);
        }
#endif
        else if (shadingModel == SHADING_MODEL_CLOTH)
        {
            directLighting += CalcClothLight(light, worldPosition, normal, viewDirection, albedo, roughness, shadingData.rgb) * shadowFactor;
        }
        else
        {
            directLighting += CalcLight(light, worldPosition, normal, viewDirection, albedo, roughness, metallic, f0, specularScale,
                anisotropy, anisotropyTangent, cavityOcclusion) * shadowFactor;
            [branch]
            if ((packedData & FLAG_FOLIAGE_TRANSMISSION) != 0u && lightType == LIGHT_TYPE_DIRECTIONAL)
            {
                // 뒤에서 비친 면은 자기 카드가 섀도맵에서 가리므로, 빛 쪽 면(-법선)으로 다시 읽어 다른 물체의 그림자만 남긴다.
                float backShadow = 1.0f;
                if (receiveShadow && lightIndex == gLightingData.CascadeShadowLight)
                    backShadow = lerp(1.0f - light.ShadowStrength, 1.0f, CalcShadowFactor(light, worldPosition, -normal, input.Position.xy));
                directLighting += CalcFoliageTransmission(light, worldPosition, normal, viewDirection, albedo) * backShadow * cloudShadow;
            }
        }
    }

    float3 kd = (1.0f - f0) * (1.0f - metallic);
    float3 diffuseIBL = float3(0.0f, 0.0f, 0.0f);
    float3 specularIBL = float3(0.0f, 0.0f, 0.0f);
    float3 coatRadiance = float3(0.0f, 0.0f, 0.0f); // ClearCoat 환경광(코트 거칠기)
    float3 skyDiffuseAmbient = float3(0.0f, 0.0f, 0.0f); // 프로브 GI 정반사 감쇠의 기준: 기존 하늘 확산 환경광(kd·알베도 제외)

    if (gLightingData.HasIBLMaps != 0u)
    {
        // ── 1. 큐브맵 텍스처 기반 고품질 Split-Sum PBR IBL ──
        float3 irradiance = gIrradianceMap.Sample(gBufferSampler, normal).rgb;
        diffuseIBL = kd * albedo * irradiance * gLightingData.IBLIntensity;
        skyDiffuseAmbient = irradiance * gLightingData.IBLIntensity;

        float3 reflectDir = reflect(-viewDirection, specularNormal);
        uint prefW = 0u, prefH = 0u, prefMips = 1u;
        gPrefilteredEnvMap.GetDimensions(0, prefW, prefH, prefMips);
        const float maxReflectionLod = max((float)prefMips - 1.0f, 0.0f);
        float3 prefilteredColor = gPrefilteredEnvMap.SampleLevel(gBufferSampler, reflectDir, roughness * maxReflectionLod).rgb;

        uint lutW = 0u, lutH = 0u;
        gBRDFLut.GetDimensions(lutW, lutH);
        float2 halfTexel = 0.5f / max(float2(lutW, lutH), float2(1.0f, 1.0f));
        float2 brdfUV = clamp(float2(normalDotView, roughness), halfTexel, 1.0f - halfTexel);
        float2 brdf = gBRDFLut.SampleLevel(gBufferSampler, brdfUV, 0).rg;
        float3 specularBRDF = f0 * brdf.x + brdf.y;
        specularIBL = prefilteredColor * specularBRDF * gLightingData.IBLIntensity;
        coatRadiance = clearCoat > 0.0f
            ? gPrefilteredEnvMap.SampleLevel(gBufferSampler, reflectDir, clearCoatRoughness * maxReflectionLod).rgb * gLightingData.IBLIntensity
            : float3(0.0f, 0.0f, 0.0f);
    }
    else if (hasSkyLight)
    {
        // ── 2. 기존 반구형 수식 기반 SkyLight 보간 ──
        float3 specularBRDF = EnvBRDFApprox(f0, roughness, normalDotView);
        diffuseIBL = kd * albedo * skyDiffuseIrradiance * gLightingData.IBLIntensity;
        skyDiffuseAmbient = skyDiffuseIrradiance * gLightingData.IBLIntensity;
        specularIBL = skySpecularRadiance * specularBRDF * gLightingData.IBLIntensity;
        coatRadiance = skySpecularRadiance * gLightingData.IBLIntensity;
    }
    else
    {
        // ── 3. 물리 기반 하늘 대기 반구형 IBL (텍스처 미지정 순수 SkyAtmosphere 씬 자동 연동) ──
        float3 zenith = max(gLightingData.SkyZenithColor, float3(0.05f, 0.05f, 0.05f)) * max(gLightingData.SkyIntensity, 0.2f);
        float3 ground = zenith * 0.25f; // 지면 반사 앰비언트 (하늘 광량의 25%)

        float upWeight = saturate(normal.y * 0.5f + 0.5f);
        float3 skyHemiDiffuse = lerp(ground, zenith, upWeight);
        diffuseIBL = kd * albedo * skyHemiDiffuse * gLightingData.IBLIntensity;
        skyDiffuseAmbient = skyHemiDiffuse * gLightingData.IBLIntensity;

        float3 reflectDir = reflect(-viewDirection, specularNormal);
        float reflUpWeight = saturate(reflectDir.y * 0.5f + 0.5f);
        float3 skyHemiSpecular = lerp(ground, zenith, reflUpWeight);
        float3 specularBRDF = EnvBRDFApprox(f0, roughness, normalDotView);
        specularIBL = skyHemiSpecular * specularBRDF * gLightingData.IBLIntensity;
        coatRadiance = skyHemiSpecular * gLightingData.IBLIntensity;
    }

    // ClearCoat 환경광: 코트가 반사한 만큼 기본 층 환경광을 줄이고 코트 반사를 더한다.
    if (clearCoat > 0.0f)
    {
        const float coatFresnel = EnvBRDFApprox(float3(0.04f, 0.04f, 0.04f), clearCoatRoughness, normalDotView).x * clearCoat;
        diffuseIBL *= 1.0f - coatFresnel;
        specularIBL = specularIBL * (1.0f - coatFresnel) + coatRadiance * coatFresnel;
    }
#ifdef BAM_PROJECT_SHADING_MODELS
    // 프로젝트 모델의 환경광: 엔진이 계산한 확산·정반사 환경광을 모델이 바꾼다(이후 그림자 바닥값·프로브 GI·RT 반사는 공통 처리).
    if (shadingModel >= SHADING_MODEL_PROJECT_FIRST)
        ProjectAmbientLight(shadingModel, projectInput, diffuseIBL, specularIBL);
#endif

    // ── 4. 그림자 음영부 앰비언트 밸런싱 (Shadow Ambient Floor) ──
    // 강한 직사광 차폐 시 완전히 새까맣게 타는(Pitch Black) 현상을 방지하고, 그림자 내부에서도 은은한 환경광 및 알베도 디테일 보존
    float ambientFloor = max(gLightingData.ShadowAmbientFloor, 0.0f);
    diffuseIBL = max(diffuseIBL, kd * albedo * ambientFloor * gLightingData.IBLIntensity);

    // ── 4-1. 프로브 GI: 볼륨 안에서는 확산 환경광을 프로브 조도로 바꾸고, 경계 밖으로 갈수록 기존 환경광과 섞는다. ──
    // 프로브의 광선이 하늘 가시성과 주변 면의 반사광을 함께 담으므로 확산 IBL을 더하지 않는다.
    // 그림자 하한은 어두운 GI를 가리므로 볼륨 안에서는 쓰지 않는다. 정반사 환경광은 아래처럼 조도비로 줄이고 레이트레이싱 반사는 그대로다.
    // 6단계의 AO는 환경광 합 전체(정반사 포함)에 이미 곱해지므로 정반사 전용 오클루전(Lagarde 식)은 따로 넣지 않는다.
    const ProbeGILightingData probeGI = gLightingData.ProbeGI;
    if (probeGI.Enabled != 0u)
    {
        const float giWeight = ProbeVolumeWeight(probeGI, worldPosition);
        if (giWeight > 0.0f)
        {
            bool probeValid;
            const float3 probeIrradiance = SampleProbeIrradiance(probeGI, worldPosition, normal, viewDirection,
                gProbeIrradianceAtlas, gProbeDistanceAtlas, gProbeData, gBufferSampler, probeValid);
            // 둘러싼 프로브가 모두 꺼졌거나 아직 갱신 전이면 기존 환경광을 쓴다.
            if (probeValid)
            {
                diffuseIBL = lerp(diffuseIBL, kd * albedo * probeIrradiance * probeGI.Intensity, giWeight);

                // 정반사 환경광의 하늘빛 감쇠(specular occlusion by irradiance ratio, 측정 전 시작값).
                // 프로브 조도가 기존 하늘 확산 환경광보다 어두울수록 그 방향으로 하늘이 가려졌다고 보고 정반사 환경광을 같은 비율로 줄인다.
                // 확산 조도의 밝기비는 반사 방향의 가시성이 아니라 법선 반구의 평균이므로 근사다(좁은 창 쪽을 보는 면은 과소 보정될 수 있음).
                // 하한 0.1은 완전히 새까만 거울면을 막는 값이다(실내에서도 닫힌 방이 아니면 주변 면의 반사광이 남는다). 1을 넘기지 않아 밝히지는 않는다.
                // giWeight로 섞으므로 BlendDistance 경계에서 연속이고, 하늘이 거의 0이면(비가 정의되지 않음) 적용하지 않는다.
                // 프로브 GI가 꺼졌거나 이번 프레임 갱신이 없으면(Enabled = 0) 이 블록에 들어오지 않아 기존 결과와 같다.
                const float3 lumaWeights = float3(0.2126f, 0.7152f, 0.0722f);
                const float skyLuma = dot(skyDiffuseAmbient, lumaWeights);
                if (skyLuma > 1e-4f)
                {
                    const float irradianceRatio = saturate(dot(probeIrradiance * probeGI.Intensity, lumaWeights) / skyLuma);
                    // 실내에서 야외 하늘 IBL이 0.1 하한으로 새지 않도록 완전히 가리고, 차폐된 몫은 실내 프로브 간접 반사로 대체한다.
                    const float3 indoorSpecular = probeIrradiance * probeGI.Intensity * EnvBRDFApprox(f0, roughness, normalDotView);
                    const float3 occludedSpecularIBL = lerp(indoorSpecular, specularIBL, irradianceRatio);
                    specularIBL = lerp(specularIBL, occludedSpecularIBL, giWeight);
                }
            }
        }
    }

    // ── 4-2. ReSTIR GI / DI 합성 (Q6-C, r.ReSTIR.Enabled 시 space4 Bindless로 읽기) ──
#if !defined(_WEBGPU_) && (defined(_DX12_) || defined(__spirv__))
    const uint restirDebugView = (gLightingData.ReSTIRDIBlendAndDebug >> 16u) & 0xFu;
    float3 restirGI = float3(0.0f, 0.0f, 0.0f);
    float3 restirDI = float3(0.0f, 0.0f, 0.0f);
    const bool hasRestirGI = (gLightingData.ReSTIRIndirectTex != INVALID_LIGHT_INDEX);
    const bool hasRestirDI = (gLightingData.ReSTIRDirectTex != INVALID_LIGHT_INDEX);
    if (hasRestirGI)
        restirGI = max(g_BindlessTextures2D[NonUniformResourceIndex(gLightingData.ReSTIRIndirectTex)].Load(pixelCoord).rgb, float3(0.0f, 0.0f, 0.0f));
    if (hasRestirDI)
        restirDI = max(g_BindlessTextures2D[NonUniformResourceIndex(gLightingData.ReSTIRDirectTex)].Load(pixelCoord).rgb, float3(0.0f, 0.0f, 0.0f));
    if (restirDebugView == 1u && hasRestirGI)
        return MakeOutput(float4(restirGI, diffuseSample.a));
    if (restirDebugView == 2u && hasRestirDI)
        return MakeOutput(float4(restirDI, diffuseSample.a));
    if (restirDebugView == 3u && (hasRestirGI || hasRestirDI))
        return MakeOutput(float4(restirDI + restirGI, diffuseSample.a));
    if (hasRestirGI && gLightingData.ReSTIRGIBlend > 0.001f)
        diffuseIBL = lerp(diffuseIBL, restirGI * kd, saturate(gLightingData.ReSTIRGIBlend));
    const float restirDIBlend = saturate(float(gLightingData.ReSTIRDIBlendAndDebug & 0xFFFFu) * 0.001f);
    if (hasRestirDI && restirDIBlend > 0.001f)
        directLighting = lerp(directLighting, restirDI, restirDIBlend);
#endif

    // ── 5. 레이트레이싱 반사: 추적한 만큼 환경광 반사를 대신한다. 실제 가림을 추적했으므로 AO는 곱하지 않는다. ──
    float3 raytracedSpecular = float3(0.0f, 0.0f, 0.0f);
    if (gLightingData.UseRaytracedReflections != 0u)
    {
        float4 reflection = gRaytracedReflection.Load(pixelCoord);
        raytracedSpecular = reflection.rgb * EnvBRDFApprox(f0, roughness, normalDotView);
        specularIBL *= 1.0f - saturate(reflection.a);
    }

    // ── 6. 앰비언트 오클루전: 환경광에만 재질 AO와 곱한다. 직접광과 레이트레이싱 반사는 이미 가림을 반영한다. ──
    if (gLightingData.UseAmbientOcclusion != 0u && (packedData & FLAG_APPLY_SSAO) != 0u)
        ambientOcclusion *= saturate(gAmbientOcclusion.Load(pixelCoord).r);

    // "GI만 보기": 간접 확산광(볼륨 밖은 기존 환경광)만 안개 없이 출력한다.
    if (probeGI.DebugView != 0u)
        return MakeOutput(float4(diffuseIBL * ambientOcclusion, diffuseSample.a));

    // Cavity는 환경 확산광에 미세 차폐로, 정반사(환경·레이트레이싱)에는 에너지 보정과 함께 곱한다.
    const float3 ambientDiffuse = diffuseIBL * cavityOcclusion * ambientOcclusion;
    const float specularAO = ComputeSpecularOcclusion(normalDotView, ambientOcclusion, roughness);
    const float3 ambientRest = specularIBL * specularScale * specularAO + raytracedSpecular * specularScale;
    if (lightingDiagnosticMode == 23u) return MakeOutput(float4(directLighting + scatterDirectDiffuse, 1.0f));
    if (lightingDiagnosticMode == 24u) return MakeOutput(float4(ambientRest + ambientDiffuse, 1.0f));
    if (lightingDiagnosticMode == 25u) return MakeOutput(float4(directionalVisibility.xxx, 1.0f));
    // Same pixel and frame: compare raw depth, receiver depth and actual directional visibility.
    // Negative sentinel for unavailable independent atlas/cascade; preserved in HDR readback.
    if (lightingDiagnosticMode == 32u)
        return MakeDiagnosticOutput(float3(debugCascade < 0.0f ? -1.0f : debugSample.r, debugReceiverDepth, directionalVisibility), diagnosticTag);
    if (lightingDiagnosticMode == 33u)
        return MakeOutput(float4(debugRawUV, debugCascade * 0.5f, 1.0f));
    if (lightingDiagnosticMode == 34u)
        return MakeDiagnosticOutput(float3(debugSample.r, debugIndependentDepth, directionalVisibility), diagnosticTag);
    // 분리하면 확산 몫(직접광 + 환경광)은 SV_TARGET1로 가고, 화면 공간 산란 패스가 번지게 한 뒤 HdrColor에 더한다.
    float3 color = ambientRest + directLighting + emission + (separateScatter ? float3(0.0f, 0.0f, 0.0f) : ambientDiffuse);
    const float3 scatterRadiance = scatterDirectDiffuse + ambientDiffuse;
    float3 scatterOut = float3(0.0f, 0.0f, 0.0f);
    float3 distanceTransmission;
    color = ApplyDistanceEffects(color, worldPosition, distanceTransmission);
    if (separateScatter)
    {
        // Scattering and fog in-scatter cancel in the diffuse-only contribution.
        scatterOut = scatterRadiance * distanceTransmission;
    }
#if DEBUG_CASCADE_COLORS
    color *= GetCascadeDebugColor(worldPosition);
#endif
#if DEBUG_TILE_LIGHT_HEATMAP
    color = ApplyTileHeatmapDebug(color, tileLightCount, input.Position.xy);
#endif
    if (any(isnan(color)) || any(isinf(color)))
        color = float3(0.0f, 0.0f, 0.0f);
    color = clamp(color, 0.0f, 65000.0f);
    if (separateScatter)
    {
        if (any(isnan(scatterOut)) || any(isinf(scatterOut)))
            scatterOut = float3(0.0f, 0.0f, 0.0f);
        scatterOut = clamp(scatterOut, 0.0f, 65000.0f);
    }
    if (lightingDiagnosticMode == 12u)
    {
        if ((uint(pixelCoord.y) % 120u) < 4u)
            return MakeOutput(float4((((gLightingData.DebugModeAndFrameSlot >> 8u) & 1u) != 0u) ? float3(1,0,1) : float3(0,1,1), 1.0f));
        const uint diag = (uint(pixelCoord.x) / 120u) % 8u;
        const float depth = gDepth.Load(pixelCoord);
        if (diag == 1u) return MakeOutput(float4(saturate((1.0f - depth) * 128.0f), frac(depth * 4096.0f), depth, 1.0f));
        if (diag == 2u) return MakeOutput(float4(frac(worldPosition / 128.0f + 0.5f), 1.0f));
        if (diag == 3u) return MakeOutput(float4(LightingMatrixFingerprint(commonData.InvViewProjection), 1.0f));
        if (diag == 4u) return MakeOutput(float4(LightingMatrixFingerprint(commonData.View), 1.0f));
        if (diag >= 5u) return MakeOutput(float4(gLightingData.CascadeShadowLight != INVALID_LIGHT_INDEX ? LightingMatrixFingerprint(gLightingData.Shadow.LightViewProjections[diag - 5u]) : 0.0f.xxx, 1.0f));
    }
    if (lightingDiagnostic)
    {
        // Thin marker encodes the active RHI frame-resource slot for frame-parity diagnosis.
        if ((uint(pixelCoord.y) % 120u) < 4u)
            return MakeOutput(float4((((gLightingData.DebugModeAndFrameSlot >> 8u) & 1u) != 0u) ? float3(1,0,1) : float3(0,1,1), 1.0f));
        const uint diag = (uint(pixelCoord.x) / 120u) % 8u;
        if (diag == 1u) return MakeOutput(float4(debugShadow,1.0f));
        if (diag == 2u) return MakeOutput(float4(debugOwner,1.0f));
        if (diag == 3u) return MakeOutput(float4(debugProjection,1.0f));
        if (diag == 4u) return MakeOutput(float4(debugSample,1.0f));
        if (diag == 5u) return MakeOutput(float4(directLighting,1.0f));
        if (diag == 6u) return MakeOutput(float4(ambientRest + ambientDiffuse,1.0f));
        if (diag == 7u) return MakeOutput(float4(distanceTransmission,1.0f));
    }
    PS_OUTPUT output = MakeOutput(float4(color, diffuseSample.a));
    if (separateScatter) output.ScatterDiffuse = float4(scatterOut, 1.0f);
    return output;
}
