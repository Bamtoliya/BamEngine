// 수면·3D 액체 전용 반해상도 DXR 레이트레이싱 반사 (UnifiedWaterLiquidPipelinePlan U1-2, cs_6_5)
// 활성 수면 평면(commonData.EnvironmentPadding.x)과 카메라 광선의 교차점에서 반사 광선을 TLAS에 발사해
// 화면 밖 절벽·나무·바위·캐릭터·배 등을 반사하고, 미스 픽셀(a=0)은 waterSurfacePS/liquidSurfaceCompositePS가
// 2순위 SSR -> 3순위 SkyView LUT/IBL로 자동 폴백한다.
#include "common.hlsli"
#include "light.hlsli"
#include "raytracing.hlsli"
#include "raytracingSurface.hlsli"
#include "probeGISample.hlsli"
#include "worldPosition.hlsli"

static const float PI = 3.14159265359f;
static const float MAX_REFLECTION_RADIANCE = 64.0f;

// DeferredSceneRaytracing.cpp의 RaytracedReflectionParams (144 bytes)와 1:1 일치
struct RaytracedReflectionParams
{
	float NormalBias;
	float DistanceBiasScale;
	float RayMaxDistance;
	float RoughnessFadeStart;
	float RoughnessFadeEnd;
	uint InstanceTable;
	uint SunLight;
	float PixelSpread;
	float3 SkyZenith;
	float IBLIntensity;
	uint HasIBLMaps;
	uint MaxHitLights;
	uint FrameIndex;
	float MirrorRoughness;
	float3 ProbeGridOrigin;
	uint ProbeGIEnabled;
	float3 ProbeGridSpacing;
	float ProbeGIIntensity;
	uint3 ProbeGridCounts;
	float ProbeGIBlendDistance;
	float ProbeGINormalBias;
	float ProbeGIViewBias;
	uint ProbeIrradianceTexture;
	uint ProbeDistanceTexture;
	uint ProbeDataTexture;
	uint3 ProbePad;
};

Texture2D<float> gDepth : register(t4, space3);
TextureCube gIrradianceMap : register(t10, space3);
RaytracingAccelerationStructure gSceneTLAS : register(t13, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gWaterReflection : register(u2, space3);
ConstantBuffer<RaytracedReflectionParams> gParams : register(b1, space3);

struct ReflectionHit
{
	uint InstanceIndex;
	uint PrimitiveIndex;
	float2 Barycentrics;
	float Distance;
	float3x4 ObjectToWorld;
	float3x4 WorldToObject;
};

bool AcceptCandidate(uint instanceIndex, uint primitiveIndex, float2 barycentrics)
{
	return PassesAlphaTest(LoadRaytracedInstance(gParams.InstanceTable, instanceIndex), primitiveIndex, barycentrics);
}

#define RESOLVE_CANDIDATES(query) \
	while (query.Proceed()) \
	{ \
		if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && \
			AcceptCandidate(query.CandidateInstanceID(), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics())) \
			query.CommitNonOpaqueTriangleHit(); \
	}

float TraceShadow(float3 origin, float3 direction)
{
	RayDesc ray;
	ray.Origin = origin;
	ray.Direction = direction;
	ray.TMin = 0.0f;
	ray.TMax = gParams.RayMaxDistance;
	RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
	query.TraceRayInline(gSceneTLAS, RAY_FLAG_NONE, RAYTRACING_MASK_REFLECTION_SHADOW, ray);
	RESOLVE_CANDIDATES(query)
	return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? 0.0f : 1.0f;
}

float DistributionGGX(float3 normal, float3 halfVector, float roughness)
{
	const float a2 = roughness * roughness * roughness * roughness;
	const float normalDotHalf = max(dot(normal, halfVector), 0.0f);
	const float denominator = normalDotHalf * normalDotHalf * (a2 - 1.0f) + 1.0f;
	return a2 / (PI * denominator * denominator);
}

float GeometrySmith(float normalDotView, float normalDotLight, float roughness)
{
	const float k = (roughness + 1.0f) * (roughness + 1.0f) / 8.0f;
	return normalDotView / (normalDotView * (1.0f - k) + k) * normalDotLight / (normalDotLight * (1.0f - k) + k);
}

float3 FresnelSchlick(float cosTheta, float3 f0)
{
	return f0 + (1.0f - f0) * pow(saturate(1.0f - cosTheta), 5.0f);
}

float3 EnvBRDFApprox(float3 f0, float roughness, float normalDotView)
{
	const float4 c0 = float4(-1.0f, -0.0275f, -0.572f, 0.022f);
	const float4 c1 = float4(1.0f, 0.0425f, 1.04f, -0.04f);
	const float4 r = roughness * c0 + c1;
	const float a004 = min(r.x * r.x, exp2(-9.28f * normalDotView)) * r.x + r.y;
	const float2 AB = float2(-1.04f, 1.04f) * a004 + r.zw;
	return f0 * AB.x + AB.y;
}

float3 ShadeWaterReflectionHit(ReflectionHit hit, float3 origin, float3 direction, float primaryDistance)
{
	const RaytracedInstance instance = LoadRaytracedInstance(gParams.InstanceTable, hit.InstanceIndex);
	const float hitDistance = hit.Distance;
	const HitSurface surface = LoadHitSurface(instance, hit.PrimitiveIndex, hit.Barycentrics, hit.ObjectToWorld, hit.WorldToObject,
		origin, direction, hitDistance, gParams.PixelSpread * (primaryDistance + hitDistance));
	const float3 position = surface.Position;
	const float3 normal = surface.Normal;
	const float3 surfaceNormal = surface.SurfaceNormal;
	const float3 albedo = surface.Albedo;
	const float roughness = surface.Roughness;
	const float metallic = surface.Metallic;
	const float ambientOcclusion = surface.AmbientOcclusion;
	const float3 emission = surface.Emission;

	const float3 viewDirection = -direction;
	const float normalDotView = max(dot(normal, viewDirection), 0.0f);
	const float3 f0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, metallic);
	const float3 diffuseColor = albedo * (1.0f - metallic);
	const float3 ambientColor = diffuseColor + EnvBRDFApprox(f0, roughness, normalDotView);
	const float3 shadowOrigin = position + surfaceNormal * (gParams.NormalBias + (primaryDistance + hitDistance) * gParams.DistanceBiasScale);

	float3 direct = float3(0.0f, 0.0f, 0.0f);
	float3 skyIrradiance = float3(0.0f, 0.0f, 0.0f);
	bool hasSkyLight = false;
	const uint lightCount = min(gLightBuffer.Load(0u), gParams.MaxHitLights);
	for (uint lightIndex = 0u; lightIndex < lightCount; ++lightIndex)
	{
		const Light light = LoadLight(lightIndex);
		if (!HasLightFlag(light.PackedFlags, LIGHT_FLAG_USE_IN_DEFERRED))
			continue;
		const bool affectsDiffuse = HasLightFlag(light.PackedFlags, LIGHT_FLAG_AFFECT_DIFFUSE);
		const bool affectsSpecular = HasLightFlag(light.PackedFlags, LIGHT_FLAG_AFFECT_SPECULAR);
		if (!affectsDiffuse && !affectsSpecular)
			continue;

		const uint lightType = GetLightType(light.PackedFlags);
		if (lightType == LIGHT_TYPE_SKY)
		{
			if (!affectsDiffuse)
				continue;
			hasSkyLight = true;
			skyIrradiance += EvaluateSkyLight(light, normal);
			continue;
		}

		float3 toLight;
		float attenuation;
		if (!EvaluateLightIncidence(light, lightType, position, toLight, attenuation))
			continue;

		const float normalDotLight = dot(normal, toLight);
		if (normalDotLight <= 0.0f || attenuation <= 0.0f)
			continue;

		float visibility = 1.0f;
		if (lightIndex == gParams.SunLight && HasLightFlag(light.PackedFlags, LIGHT_FLAG_CAST_SHADOWS))
			visibility = lerp(1.0f - light.ShadowStrength, 1.0f, TraceShadow(shadowOrigin, toLight));

		const float3 halfVector = normalize(viewDirection + toLight);
		const float3 fresnel = FresnelSchlick(max(dot(halfVector, viewDirection), 0.0f), f0);
		const float3 radiance = light.Color * light.Intensity * attenuation * normalDotLight * visibility;
		if (affectsDiffuse)
			direct += (1.0f - fresnel) * diffuseColor / PI * radiance;
		if (affectsSpecular)
		{
			const float ndf = DistributionGGX(normal, halfVector, roughness);
			const float geometry = GeometrySmith(normalDotView, normalDotLight, roughness);
			direct += ndf * geometry * fresnel / max(4.0f * normalDotView * normalDotLight, 0.0001f) * radiance;
		}
	}

	float3 irradiance;
	if (gParams.HasIBLMaps != 0u)
		irradiance = gIrradianceMap.SampleLevel(gBindlessSampler, normal, 0.0f).rgb;
	else if (hasSkyLight)
		irradiance = skyIrradiance;
	else
		irradiance = lerp(gParams.SkyZenith * 0.25f, gParams.SkyZenith, saturate(normal.y * 0.5f + 0.5f));

	float3 ambientRadiance = irradiance * gParams.IBLIntensity;
	if (gParams.ProbeGIEnabled != 0u)
	{
		ProbeGILightingData gi;
		gi.GridOrigin = gParams.ProbeGridOrigin;
		gi.Enabled = 1u;
		gi.GridSpacing = gParams.ProbeGridSpacing;
		gi.Intensity = gParams.ProbeGIIntensity;
		gi.GridCounts = gParams.ProbeGridCounts;
		gi.BlendDistance = gParams.ProbeGIBlendDistance;
		gi.NormalBias = gParams.ProbeGINormalBias;
		gi.ViewBias = gParams.ProbeGIViewBias;
		gi.DebugView = 0u;
		gi._Pad = 0u;

		const float giWeight = ProbeVolumeWeight(gi, position);
		if (giWeight > 0.0f)
		{
			bool probeValid = false;
			const float3 probeIrradiance = SampleProbeIrradiance(gi, position, normal, viewDirection,
				gBindlessTextures[gParams.ProbeIrradianceTexture],
				gBindlessTextures[gParams.ProbeDistanceTexture],
				gBindlessTextures[gParams.ProbeDataTexture],
				gBindlessSampler, probeValid);
			if (probeValid)
				ambientRadiance = lerp(ambientRadiance, probeIrradiance * gi.Intensity, giWeight);
		}
	}
	return direct + ambientColor * ambientRadiance * ambientOcclusion + emission;
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
	uint width = 0u, height = 0u;
	gWaterReflection.GetDimensions(width, height);
	if (dispatchId.x >= width || dispatchId.y >= height)
		return;

	float4 result = float4(0.0f, 0.0f, 0.0f, 0.0f);
	if (commonData.EnvironmentPadding.y <= 0.001f)
	{
		gWaterReflection[dispatchId.xy] = result;
		return;
	}

	const float waterLevel = commonData.EnvironmentPadding.x;
	const float3 origin = commonData.CameraPos;
	// 수중 카메라에서는 WaterUndersideReflection(스넬 창/전반사)이 담당하므로 추적 생략
	if (origin.y < waterLevel - 0.02f)
	{
		gWaterReflection[dispatchId.xy] = result;
		return;
	}

	const float2 uv = (float2(dispatchId.xy) + 0.5f) / float2(width, height);
	const float2 ndc = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
	const float4 farClip = mul(commonData.InvViewProjection, float4(ndc, 0.5f, 1.0f));
	const float3 rayDir = normalize(farClip.xyz / max(farClip.w, 1e-5f) - origin);

	// 카메라 광선과 정지 수면 평면 y = waterLevel 교차
	if (rayDir.y < -1e-4f)
	{
		const float tWater = (waterLevel - origin.y) / rayDir.y;
		if (tWater > 0.05f && tWater < gParams.RayMaxDistance)
		{
			// 불투명 지형/바위가 수면보다 앞에 있으면(수면이 가려짐) 레이 발사 생략
			bool occluded = false;
			uint depthW = 0u, depthH = 0u;
			gDepth.GetDimensions(depthW, depthH);
			if (depthW > 0u && depthH > 0u)
			{
				const int2 depthPixel = min(int2(uv * float2(depthW, depthH)), int2(depthW - 1u, depthH - 1u));
				const float ndcDepth = gDepth.Load(int3(depthPixel, 0));
				if (ndcDepth < 0.99999f)
				{
					const float3 opaquePos = ReconstructWorldPosition(uv, ndcDepth);
					if (length(opaquePos - origin) < tWater - 0.25f)
						occluded = true;
				}
			}

			if (!occluded)
			{
				const float3 waterPos = origin + rayDir * tWater;
				const float3 reflDir = normalize(float3(rayDir.x, -rayDir.y, rayDir.z));
				RayDesc ray;
				ray.Origin = float3(waterPos.x, waterLevel + 0.06f, waterPos.z);
				ray.Direction = reflDir;
				ray.TMin = 0.02f;
				ray.TMax = gParams.RayMaxDistance;

				RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
				query.TraceRayInline(gSceneTLAS, RAY_FLAG_NONE, RAYTRACING_MASK_REFLECTION, ray);
				RESOLVE_CANDIDATES(query)

				if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
				{
					ReflectionHit hit;
					hit.InstanceIndex = query.CommittedInstanceID();
					hit.PrimitiveIndex = query.CommittedPrimitiveIndex();
					hit.Barycentrics = query.CommittedTriangleBarycentrics();
					hit.Distance = query.CommittedRayT();
					hit.ObjectToWorld = query.CommittedObjectToWorld3x4();
					hit.WorldToObject = query.CommittedWorldToObject3x4();
					const float3 radiance = ShadeWaterReflectionHit(hit, ray.Origin, reflDir, tWater);
					const bool invalid = any(isnan(radiance)) || any(isinf(radiance));
					const float brightest = max(radiance.r, max(radiance.g, radiance.b));
					const float3 clamped = radiance * min(1.0f, MAX_REFLECTION_RADIANCE / max(brightest, 1e-4f));
					if (!invalid)
						result = float4(clamped, 1.0f);
				}
			}
		}
	}

	gWaterReflection[dispatchId.xy] = result;
}
