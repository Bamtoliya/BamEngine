#ifndef BAM_FOLIAGE_WIND_HLSLI
#define BAM_FOLIAGE_WIND_HLSLI

#include "common.hlsli"
#include "instanceData.hlsli"
#include "foliageTreeSpace.hlsli"
#include "foliageCard.hlsli"

float3 ComputeGrassInteraction(float3 worldPosition, uint count)
{
	float3 bend = 0.0f;
	float influenceSum = 0.0f;
	for (uint i = 0u; i < count; ++i)
	{
		const float4 interactor = commonData.FoliageWind.Interactors[i];
		const float3 delta = worldPosition - interactor.xyz;
		const float distanceSq = dot(delta, delta);
		if (distanceSq >= interactor.w * interactor.w)
			continue;

		const float influence = 1.0f - smoothstep(0.0f, interactor.w, sqrt(distanceSq));
		const float2 push = delta.xz * rsqrt(max(dot(delta.xz, delta.xz), 0.01f));
		bend += influence * float3(0.65f * push.x, -0.35f, 0.65f * push.y);
		influenceSum += influence;
	}
	return bend / max(1.0f, influenceSum);
}

float3 ComputeFoliageWindOffset(float3 localPosition, float3 worldPosition, InstanceData instance)
{
	const float foliage = instance.PickingData.w;
	[branch] if (foliage == 0.0f)
		return 0.0f;

	const float4 wind = commonData.FoliageWind.DirectionSpeedStrength;
	const float4 gust = commonData.FoliageWind.GustTurbulenceCount;
	const uint interactorCount = min((uint)gust.w, 8u);
	const bool hasWind = wind.w > 0.0f && dot(wind.xy, wind.xy) > 0.0f;
	const bool grass = foliage > 0.0f;
	if (!grass && (GetFoliageMode(instance) & 1u) == 0u) return 0.0f;
	if (!hasWind && (!grass || interactorCount == 0u))
		return 0.0f;

	// F2 카드의 로컬 Y는 TexCoord.y와 정점 알파와 동일하다. 깊이 전용 VS도 여기서 같은 가중치를 얻는다.
	const bool modelTree = (GetFoliageMode(instance) & 8u) != 0u;
	const float modelY = modelTree ? mul(foliagePartToModel, float4(localPosition, 1.0f)).y : localPosition.y;
	const float4 shape = modelTree ? foliageModelShape : instance.CustomData;
	const float height = grass ? GrassHeight(localPosition.y, instance.CustomData, saturate(localPosition.y)) : saturate((modelY - shape.x) * shape.y);
	const float weight = height * height;
	float3 offset = 0.0f;

	[branch] if (hasWind)
	{
		const float t = commonData.Time;
		const float along = dot(worldPosition.xz, wind.xy);
		const float across = dot(worldPosition.xz, float2(-wind.y, wind.x));
		const float flow = along - t * wind.z;
		// 잔디는 약 20m 파장의 공통 물결로 함께 눕고, 3m 안팎의 보조 물결이 떨림을 더한다. 짧은 주 파장은 1m 간격 카드가 제각각 흔들려 지글거렸다.
		const float primary = grass ? flow * 0.32f + across * 0.09f : flow * 0.85f + across * 0.23f;
		const float secondary = grass ? flow * 1.9f - across * 0.7f : flow * 1.73f - across * 0.56f;
		const float gustGain = 1.0f + gust.y * (0.5f + 0.5f * sin(t * gust.x * 6.2831853f - along * 0.1f));
		const float3 direction = float3(wind.x, 0.0f, wind.y);

		if (grass)
		{
			const float wave = 0.55f + 0.38f * sin(primary) + 0.07f * gust.z * sin(secondary);
			offset = (direction - float3(0.0f, 0.12f * weight, 0.0f)) * (wind.w * gustGain * wave * weight);
		}
		else
		{
			// 같은 나무의 줄기는 원점 위상으로 함께 움직이고, 수관 정점은 더 짧은 파장을 사용한다.
			const float2 origin = modelTree ? instance.CustomData.xz : float2(instance.WorldMatrix[0][3], instance.WorldMatrix[2][3]);
			const float trunkPhase = (dot(origin, wind.xy) - t * wind.z) * 0.24f;
			const float trunk = 0.6f + 0.4f * sin(trunkPhase);
			const float canopy = smoothstep(0.4f, 0.9f, height);
			const float flutter = sin(secondary * 5.0f + worldPosition.y * 4.0f) * canopy * (0.04f + 0.18f * gust.z);
			const float3 lateral = float3(-wind.y, 0.45f, wind.x);
			offset = wind.w * gustGain * (0.85f * trunk * weight * direction + flutter * lateral);
		}
	}

	[branch] if (grass && interactorCount != 0u)
		offset += weight * ComputeGrassInteraction(worldPosition, interactorCount);
	return offset;
}

#endif
