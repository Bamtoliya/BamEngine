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

float3 ComputeFoliageWindOffset(float3 localPosition, float3 worldPosition, InstanceData instance, float4 vertexColor = float4(1.0f, 1.0f, 1.0f, 1.0f))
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
	const float3 modelPos = modelTree ? mul(foliagePartToModel, float4(localPosition, 1.0f)).xyz : localPosition;
	const float modelY = modelPos.y;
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
			// Phase 4-A: 경량 SpeedTree 3단계 나무 바람 (1: 줄기 굽힘, 2: 가지 흔들림, 3: 잎 떨림)
			// 정점 컬러(R=줄기 굽힘, G=가지 위상, B=잎 떨림)가 칠해져 있으면 우선 사용하고, 미페인트(1,1,1) 모델은 높이·수평 반경으로 자동 추정한다.
			const bool hasPaintedWind = min(vertexColor.r, min(vertexColor.g, vertexColor.b)) < 0.99f;
			const float2 origin = modelTree ? instance.CustomData.xz : float2(instance.WorldMatrix[0][3], instance.WorldMatrix[2][3]);
			const float radial = length(modelPos.xz);
			const float radialFactor = saturate(radial * max(shape.y, 0.25f) * 1.4f);

			const float trunkWeight = hasPaintedWind ? (vertexColor.r * vertexColor.r) : weight;
			const float branchPhaseOffset = hasPaintedWind ? (vertexColor.g * 6.2831853f) : atan2(modelPos.z, modelPos.x);
			const float branchWeight = hasPaintedWind ? saturate(vertexColor.r * 0.5f + vertexColor.b * 0.5f) : (smoothstep(0.25f, 0.85f, height) * radialFactor);
			const float flutterWeight = hasPaintedWind ? vertexColor.b : (smoothstep(0.4f, 0.9f, height) * (0.35f + 0.65f * radialFactor));

			const float3 lateral = float3(-wind.y, 0.0f, wind.x);
			const float treeSpeed = min(wind.z, 6.0f);
			// 1단계(줄기): 주기 ~6~8초의 묵직한 저주파 굽힘
			const float trunkPhase = dot(origin, wind.xy) * 0.12f - t * treeSpeed * 0.16f;
			const float trunkWave = 0.55f + 0.45f * sin(trunkPhase);
			const float3 trunkOffset = (direction - float3(0.0f, 0.12f * trunkWeight, 0.0f)) * (0.55f * trunkWave * trunkWeight);

			// 2단계(가지): 주기 ~3~4초의 방향별 독립 출렁임
			const float branchPhase = dot(origin, wind.xy) * 0.25f - t * treeSpeed * 0.32f + branchPhaseOffset;
			const float branchWave = sin(branchPhase) * 0.70f + sin(branchPhase * 1.73f) * 0.30f;
			const float3 branchOffset = (direction * 0.6f + lateral * 0.4f + float3(0.0f, 0.18f, 0.0f)) * (0.12f * branchWave * branchWeight * (0.6f + 0.4f * gust.z));

			// 3단계(잎 떨림): 초당 ~1회 안팎의 부드러운 살랑임(고주파 경련·섀도맵 지글거림 방지)
			const float flutterFreq = dot(worldPosition.xz, float2(0.55f, 0.43f)) + worldPosition.y * 0.65f - t * treeSpeed * 1.15f + branchPhaseOffset;
			const float3 flutterDir = float3(-wind.y, 0.45f, wind.x) * sin(flutterFreq) + direction * (0.4f * cos(flutterFreq * 1.31f));
			const float3 flutterOffset = flutterDir * (flutterWeight * (0.015f + 0.045f * gust.z));

			offset = wind.w * gustGain * (trunkOffset + branchOffset + flutterOffset);
		}
	}

	[branch] if (grass && interactorCount != 0u)
		offset += weight * ComputeGrassInteraction(worldPosition, interactorCount);
	return offset;
}

#endif
