#ifndef BAM_FOLIAGE_WIND_HLSLI
#define BAM_FOLIAGE_WIND_HLSLI

#include "common.hlsli"
#include "instanceData.hlsli"
#include "foliageTreeSpace.hlsli"
#include "foliageCard.hlsli"

Texture2D<float4> g_FoliageTrailMap : register(t23, space3);

float3 SampleFoliageTrail(float3 worldPos)
{
	const float4 bounds = commonData.FoliageWind.TrailOriginAndInvSpan;
	if (bounds.w <= 0.5f)
		return 0.0f;

	const float2 uv = (worldPos.xz - bounds.xy) * bounds.z;
	if (any(uv <= 0.0f) || any(uv >= 1.0f))
		return 0.0f;

	uint w, h;
	g_FoliageTrailMap.GetDimensions(w, h);
	if (w == 0u || h == 0u)
		return 0.0f;

	const float2 texelPos = uv * float2(w, h) - 0.5f;
	const int2 p0 = clamp(int2(floor(texelPos)), int2(0, 0), int2(w - 1u, h - 1u));
	const int2 p1 = min(p0 + int2(1, 1), int2(w - 1u, h - 1u));
	const float2 f = frac(max(texelPos, 0.0f));

	const float w00 = (1.0f - f.x) * (1.0f - f.y);
	const float w10 = f.x * (1.0f - f.y);
	const float w01 = (1.0f - f.x) * f.y;
	const float w11 = f.x * f.y;

	const float4 s00 = g_FoliageTrailMap.Load(int3(p0.x, p0.y, 0));
	const float4 s10 = g_FoliageTrailMap.Load(int3(p1.x, p0.y, 0));
	const float4 s01 = g_FoliageTrailMap.Load(int3(p0.x, p1.y, 0));
	const float4 s11 = g_FoliageTrailMap.Load(int3(p1.x, p1.y, 0));

	const float strength = saturate(s00.b * w00 + s10.b * w10 + s01.b * w01 + s11.b * w11);
	if (strength <= 0.005f)
		return 0.0f;

	// 빈 텍셀(b=0, a=0)이 자국 높이를 0으로 끌어내리지 않도록 strength 가중 평균으로 trailY를 복원한다.
	const float yWeight = max(s00.b * w00 + s10.b * w10 + s01.b * w01 + s11.b * w11, 1e-4f);
	const float trailY = (s00.a * s00.b * w00 + s10.a * s10.b * w10 + s01.a * s01.b * w01 + s11.a * s11.b * w11) / yWeight;
	const float verticalDist = abs(worldPos.y - trailY);
	const float verticalAtten = 1.0f - smoothstep(0.4f, 1.6f, verticalDist);
	const float finalStrength = strength * verticalAtten;
	if (finalStrength <= 0.005f)
		return 0.0f;

	const float2 blendedDir = s00.rg * w00 + s10.rg * w10 + s01.rg * w01 + s11.rg * w11;
	const float dirLenSq = dot(blendedDir, blendedDir);
	const float2 dir = dirLenSq > 1e-4f ? (blendedDir * rsqrt(dirLenSq)) : float2(0.0f, 0.0f);
	return float3(dir, finalStrength);
}

float3 ComputeGrassInteraction(float3 worldPosition, uint count)
{
	float2 pushSum = 0.0f;
	float influenceSum = 0.0f;
	float maxInfluence = 0.0f;
	for (uint i = 0u; i < count; ++i)
	{
		const float4 interactor = commonData.FoliageWind.Interactors[i];
		const float3 delta = worldPosition - interactor.xyz;
		const float distanceSq = dot(delta, delta);
		if (distanceSq >= interactor.w * interactor.w)
			continue;

		const float interactorStrength = saturate(commonData.FoliageWind.InteractorStrengths[i >> 2u][i & 3u]);
		const float influence = (1.0f - smoothstep(interactor.w * 0.35f, interactor.w, sqrt(distanceSq))) * interactorStrength;
		const float2 push = delta.xz * rsqrt(max(dot(delta.xz, delta.xz), 0.01f));
		pushSum += push * influence;
		influenceSum += influence;
		maxInfluence = max(maxInfluence, influence);
	}
	if (influenceSum <= 1e-4f)
		return 0.0f;
	const float pushLenSq = dot(pushSum, pushSum);
	const float2 dir = pushLenSq > 1e-4f ? (pushSum * rsqrt(pushLenSq)) : float2(0.0f, 0.0f);
	return float3(dir, saturate(maxInfluence));
}

float3 ComputeFoliageWindOffset(float3 localPosition, float3 worldPosition, InstanceData instance, float4 vertexColor = float4(1.0f, 1.0f, 1.0f, 1.0f), float windTime = commonData.Time)
{
	const float foliage = instance.PickingData.w;
	[branch] if (foliage == 0.0f)
		return 0.0f;

	const float4 wind = commonData.FoliageWind.DirectionSpeedStrength;
	const float4 gust = commonData.FoliageWind.GustTurbulenceCount;
	const uint interactorCount = min((uint)gust.w, 8u);
	const bool hasWind = wind.w > 0.0f && dot(wind.xy, wind.xy) > 0.0f;
	const bool grass = foliage > 0.0f;
	const bool hasTrail = grass && commonData.FoliageWind.TrailOriginAndInvSpan.w > 0.5f;
	const float weatherAccum = (commonData.WeatherParams.y >= 0.5f) ? saturate(commonData.WeatherParams.x) : 0.0f;
	const float weatherRain = saturate(commonData.WeatherParams.z);
	if (!grass && (GetFoliageMode(instance) & 1u) == 0u) return 0.0f;
	if (!hasWind && weatherAccum <= 0.001f && weatherRain <= 0.01f && (!grass || (interactorCount == 0u && !hasTrail)))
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
		const float t = windTime;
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

	// Phase W2: 빗물 무게 처짐·미세 떨림 및 눈/재 적설 하중 처짐(Weight Droop)
	if (weatherAccum > 0.001f)
	{
		offset *= (1.0f - 0.50f * weatherAccum);
		const float treeRadial = saturate(length(modelPos.xz) * max(shape.y, 0.25f) * 1.4f);
		const float treeCanopyDroop = smoothstep(0.25f, 0.85f, height) * (0.25f + 0.75f * treeRadial);
		offset.y -= grass ? (0.24f * weatherAccum * weight) : (0.48f * weatherAccum * treeCanopyDroop);
	}
	if (weatherRain > 0.01f)
	{
		const float jitterPhase = dot(worldPosition.xz, float2(7.3f, 5.1f)) + windTime * 11.0f;
		const float rainJitter = sin(jitterPhase) * cos(jitterPhase * 1.7f) * 0.012f * weatherRain * weight;
		offset.y -= (grass ? 0.08f : 0.05f) * weatherRain * weight;
		offset.y += rainJitter;
	}

	[branch] if (grass && (interactorCount != 0u || hasTrail))
	{
		// 정점별 worldPosition을 쓰면 인터랙터 중심선을 걸친 잎의 좌우 정점이 반대 방향으로 밀려 잎 폭이 넓적하게 찢어진다.
		// 인스턴스 원점 기준으로 방향·강도를 통일해 블레이드 폭을 보존한다.
		const float3 instanceOrigin = float3(instance.WorldMatrix[0][3], instance.WorldMatrix[1][3], instance.WorldMatrix[2][3]);
		const float3 liveBend = interactorCount != 0u ? ComputeGrassInteraction(instanceOrigin, interactorCount) : 0.0f;
		const float3 trailBend = hasTrail ? SampleFoliageTrail(instanceOrigin) : 0.0f;
		const bool useLive = liveBend.z >= trailBend.z;
		const float2 bendDir = useLive ? liveBend.xy : trailBend.xy;
		const float bendStrength = max(liveBend.z, trailBend.z);
		if (bendStrength > 0.005f)
		{
			// 눌려있는 동안은 바람 흔들림을 억제해 자국이 선명하게 드러나고, 서서히 원복되며 다시 바람을 타도록 한다.
			offset *= (1.0f - 0.85f * bendStrength);
			// 호의 길이 보존(Arc-Length Preservation) 회전: 블레이드 길이가 늘어나지 않고 뿌리 축 기준으로 눕혀진다.
			const float verticalScale = length(float3(instance.WorldMatrix[0][1], instance.WorldMatrix[1][1], instance.WorldMatrix[2][1]));
			const float worldH = max(localPosition.y * verticalScale, 0.0f);
			const float angle = bendStrength * 1.35f; // 최대 ~77도 눕힘
			const float s = sin(angle);
			const float c = cos(angle);
			offset += float3(worldH * s * bendDir.x, -worldH * (1.0f - c), worldH * s * bendDir.y);
		}
	}
	return offset;
}

#endif
